#!/usr/bin/env python3
"""Seeded storms for OpenDPlay. See README.md next to this file.

  storm.py run --version new --arena 0 --seed 1 --minutes 10 [--profile mix]
  storm.py replay FILE --version new --arena 0 [--times 3] [--observe 70]
  storm.py minimise FILE --version new --arena 0 [--times 2]
  storm.py show --seed 7 [--profile mix]
  storm.py summary RESULTS.jsonl...

A schedule is text, one event a line, in milliseconds:
  500 join 3 | 2000 crash 3 | 2500 leave 4 | 3000 freeze 0 6000 | 3000 unplug 2 9000
Machine 0 is the host, 1 to 7 are guests, 8 is the guest on the host's own PC.
"""
import argparse
import collections
import json
import os
import random
import selectors
import signal
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.environ.get("BIN", os.path.join(HERE, "bin"))
LOCAL = 8
CODES = {0: "OK", -1: "ARGUMENT", -2: "STATE", -3: "IO", -4: "TIMEOUT", -5: "PASSWORD", -6: "FULL",
         -7: "REFUSED", -8: "PROTOCOL", -9: "NO_PLAYER"}
QUIET, GHOST = 2000, 62500


def now():
    return time.monotonic_ns() // 1000000


def ip(*args, check=True):
    return subprocess.run(["ip", *args], check=check, capture_output=True, text=True)


class Arena:
    """A private switch with a host and seven other PCs. Nothing outside it is touched."""

    def __init__(self, number):
        self.number = number
        self.switch = f"odp-{number}-sw"
        self.spaces = [f"odp-{number}-h"] + [f"odp-{number}-g{i}" for i in range(1, 8)]
        self.created = []
        try:
            self.add(self.switch)
            ip("-n", self.switch, "link", "add", "odp-br", "type", "bridge", "forward_delay", "0", "stp_state", "0")
            ip("-n", self.switch, "link", "set", "odp-br", "up")
            for i, space in enumerate(self.spaces):
                self.plug(i, space)
        except BaseException:
            self.teardown()
            raise

    def add(self, space):
        ip("netns", "add", space)
        self.created.append(space)

    def plug(self, i, space):
        self.add(space)
        ip("-n", self.switch, "link", "add", f"odp-p{i}", "type", "veth", "peer", "name", "odp-e0", "netns", space)
        ip("-n", self.switch, "link", "set", f"odp-p{i}", "master", "odp-br", "up")
        ip("-n", space, "addr", "add", f"{self.address(i)}/24", "dev", "odp-e0")
        ip("-n", space, "link", "set", "lo", "up")
        ip("-n", space, "link", "set", "odp-e0", "up")

    @staticmethod
    def address(i):
        return "10.77.0.1" if i in (0, LOCAL) else f"10.77.0.{10 + i}"

    def space(self, i):
        return self.spaces[0 if i == LOCAL else i]

    def cable(self, i, up):
        ip("-n", self.switch, "link", "set", f"odp-p{i}", "up" if up else "down")

    def forget(self):
        """Forget who has which hardware address. A storm must not depend on the one before."""
        for space in self.spaces:
            ip("-n", space, "neigh", "flush", "all", check=False)

    def teardown(self):
        while self.created:
            ip("netns", "del", self.created.pop(), check=False)


class Player:
    """One process. A machine which comes back has a new Player."""

    def __init__(self, storm, slot, attempts):
        self.slot, self.storm = slot, storm
        self.name = "Host" if slot == 0 else "Local" if slot == LOCAL else f"G{slot}"
        self.born, self.died, self.how = now(), None, None
        self.id = self.system = None
        self.ids = set()
        self.joined_at = self.left_at = None
        self.over = False        # gave up
        self.attempts = []       # dicts: start, end, code, took
        self.searching = self.born
        self.roster, self.heard, self.heard_all = None, set(), set()
        self.frozen_until = 0
        self.last_word = self.born
        self.buffer = b""
        self.expect_exit = False
        self.dump = []
        self.errors = f"{storm.errors}.{slot}.{len(storm.players)}"
        o = storm.options
        role = "host" if slot == 0 else "guest"
        browse = o.get("browse", 0)
        if isinstance(browse, list):
            browse = browse[slot]
        target = "127.0.0.1" if slot == LOCAL else Arena.address(0)
        self.proc = subprocess.Popen(
            [f"{BIN}/agent-{storm.version}", storm.arena.space(slot), role, self.name, target, str(o["max"]),
             str(o["frames"][slot]), str(o["traffic"]), str(attempts), str(o["gap"]), str(browse)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=open(self.errors, "wb"),
            env={"ASAN_OPTIONS": "exitcode=99:detect_leaks=1", "UBSAN_OPTIONS": "print_stacktrace=1:halt_on_error=1",
                 "PATH": "/usr/bin:/bin"})
        os.set_blocking(self.proc.stdout.fileno(), False)

    def tell(self, text):
        try:
            self.proc.stdin.write((text + "\n").encode())
            self.proc.stdin.flush()
        except (BrokenPipeError, ValueError):
            pass

    @property
    def alive(self):
        return self.died is None and self.left_at is None

    @property
    def present(self):
        return self.alive and self.id is not None


def generate(seed, profile):
    """The whole storm comes from the seed. What happens in it depends on timing."""
    rnd = random.Random(f"{seed}/{profile}")
    options = {
        "max": rnd.choice([16, 16, 9, 9, 6]),
        "frames": [rnd.choice([16, 16, 33])] + [rnd.choice([16, 20, 33]) for _ in range(8)],
        "traffic": rnd.choice([0, 50, 100, 250]),
        "gap": rnd.choice([400, 900]),
    }
    options["browse"] = random.Random(f"{seed}/{profile}/browse").choice([0, 0, 1000, 4000])
    if profile == "slots":
        options["max"] = rnd.choice([4, 5, 6])
    length = rnd.randint(9000, 20000)
    pace = rnd.choice([250, 500, 900])
    cables = profile in ("mix", "slots", "long") and rnd.random() < 0.6
    events, t = [], 200.0
    there, frozen, unplugged = set(), {}, {}
    guests = list(range(1, 9))

    def add(at, op, slot, arg=None):
        events.append([int(at), op, slot] + ([] if arg is None else [int(arg)]))

    first = rnd.sample(guests, rnd.randint(2, 7))
    together = rnd.random() < 0.5
    for i, slot in enumerate(first):
        add(t + (0 if together else i * rnd.randint(100, 600)), "join", slot)
        there.add(slot)
    t += rnd.randint(300, 2500)
    absent_until = {}
    while t < length:
        t += rnd.expovariate(1 / pace)
        absent = [s for s in guests if s not in there and absent_until.get(s, 0) < t]
        present = [s for s in guests if s in there]
        roll = rnd.random()
        if roll < 0.24 and absent:
            count = 1 if rnd.random() < 0.6 else rnd.randint(2, 4)
            for slot in rnd.sample(absent, min(count, len(absent))):
                add(t, "join", slot)
                there.add(slot)
                fate = rnd.random()
                if fate < 0.12:             # dies in the doorway
                    add(t + rnd.randint(20, 500), "crash", slot)
                    there.discard(slot)
                    absent_until[slot] = t + 500
                elif fate < 0.18:
                    add(t + rnd.randint(20, 400), "freeze", slot, rnd.randint(500, 9000))
        elif roll < 0.38 and present:
            slot = rnd.choice(present)
            add(t, "leave", slot)
            there.discard(slot)
            if rnd.random() < 0.5:
                back = t + rnd.choice([rnd.randint(10, 400), rnd.randint(400, 6000)])
                add(back, "join", slot)
                there.add(slot)
            elif absent and rnd.random() < 0.5:
                other = rnd.choice(absent)  # one goes as another arrives
                add(t + rnd.randint(-150, 150), "join", other)
                there.add(other)
        elif roll < 0.60 and present:
            slot = rnd.choice(present)
            add(t, "crash", slot)
            there.discard(slot)
            if rnd.random() < 0.75:
                back = t + rnd.choice([rnd.randint(20, 1500), rnd.randint(1500, 7000)])
                add(back, "join", slot)
                there.add(slot)
        elif roll < 0.80:
            slot = 0 if rnd.random() < 0.2 else rnd.choice(present) if present else 0
            if frozen.get(slot, 0) < t:
                ms = rnd.choice([rnd.randint(500, 2500), rnd.randint(500, 9000)])
                add(t, "freeze", slot, ms)
                frozen[slot] = t + ms
        elif cables:
            candidates = [s for s in present if s != LOCAL] or [0]
            slot = 0 if rnd.random() < 0.12 else rnd.choice(candidates)
            if unplugged.get(slot, 0) < t:
                ms = rnd.choice([rnd.randint(300, 3000), rnd.randint(2000, 20000)])
                add(t, "unplug", slot, ms)
                unplugged[slot] = t + ms
    events.sort(key=lambda e: e[0])
    return options, events


def to_text(options, events, note=""):
    lines = [f"# {note}"] if note else []
    lines.append("options " + json.dumps(options))
    lines += [" ".join(map(str, e)) for e in events]
    return "\n".join(lines) + "\n"


def from_text(text):
    options = {"max": 16, "frames": [16] * 9, "traffic": 100, "gap": 900}
    events = []
    for line in text.splitlines():
        line = line.split("#")[0].strip()
        if line.startswith("options"):
            options.update(json.loads(line[7:]))
        elif line:
            words = line.split()
            events.append([int(words[0]), words[1], *map(int, words[2:])])
    return options, sorted(events, key=lambda e: e[0])


class Storm:
    def __init__(self, arena, version, options, events, label, long=False, observe=0, attempts=4, scratch=None):
        self.arena, self.version, self.options, self.events = arena, version, options, events
        self.label, self.long, self.observe, self.attempts = label, long, observe, attempts
        self.scratch = scratch
        self.selector = selectors.DefaultSelector()
        self.players, self.at, self.timers, self.log = [], {}, [], []
        self.wanted = set()
        self.froze, self.cut = collections.defaultdict(list), collections.defaultdict(list)
        self.violations, self.notes = [], collections.Counter()
        self.host_count, self.admitted = [], []
        self.nonce = 0
        self.closing = False
        self.stats = collections.Counter()
        self.join_times = []
        self.t0 = now()

    def cable(self, slot):
        """The guest on the host's PC shares the host's cable."""
        return self.cut[0 if slot == LOCAL else slot]

    # ---- log and bookkeeping
    def write(self, text, t=None):
        self.log.append(f"{(now() if t is None else t) - self.t0:7d} {text}")

    def violate(self, kind, detail, **tags):
        self.violations.append({"kind": kind, "detail": detail, "tags": tags, "at": now() - self.t0})
        self.write(f"!!! {kind}: {detail} {tags if tags else ''}")

    def during(self, spans, a, b):
        return any(s < b and (e is None or e > a) for s, e in spans)

    def owner_of(self, player_id):
        for p in reversed(self.players):
            if player_id in p.ids:
                return p
        return None

    # ---- processes
    def start(self, slot):
        p = Player(self, slot, self.attempts)
        self.players.append(p)
        self.at[slot] = p
        self.selector.register(p.proc.stdout, selectors.EVENT_READ, p)
        return p

    def finish(self, p):
        """The pipe is closed, so the process is over or about to be."""
        self.selector.unregister(p.proc.stdout)
        p.proc.stdout.close()
        try:
            code = p.proc.wait(5)
        except subprocess.TimeoutExpired:
            self.violate("hang", f"{p.name} does not exit")
            p.proc.kill()
            code = p.proc.wait()
        if p.died is None:
            p.died = now()
        with open(p.errors, "rb") as f:
            text = f.read().decode(errors="replace")
        if text.strip():
            self.violate("sanitizer", f"{p.name}: {text[:3000]}")
        elif code != 0 and p.how != "crash":
            self.violate("exit", f"{p.name} ended with {code}")
        if p.slot in self.wanted and not self.closing:
            self.wanted.discard(p.slot)
            self.write(f"start {p.name} again (its predecessor has gone)")
            self.start(p.slot)

    def read(self, p):
        try:
            data = os.read(p.proc.stdout.fileno(), 65536)
        except BlockingIOError:
            return
        if not data:
            self.finish(p)
            return
        p.buffer += data
        *lines, p.buffer = p.buffer.split(b"\n")
        for line in lines:
            self.hear(p, line.decode(errors="replace"))

    def hear(self, p, line):
        stamp, _, text = line.partition(" ")
        t = int(stamp)
        p.last_word = t
        word, *args = text.split()
        if not word.startswith(("GOT", "ROSTER", "STATE", "DUMP")):
            self.write(f"{p.name:5s} {text}", t)
        if word == "HOSTING":
            p.id = int(args[0], 16)
            p.ids.add(p.id)
            p.joined_at = t
            self.host_count.append((t, {p.id}))
        elif word == "SEARCH":
            p.searching = t
        elif word == "START":
            p.attempts.append({"start": t, "end": None, "code": None, "search": p.searching})
        elif word == "IDS":
            p.ids.update(int(a, 16) for a in args if a != "0")
        elif word == "RESULT":
            a = p.attempts[-1]
            a["end"], a["code"], a["took"] = t, int(args[1]), int(args[2])
            if a["code"] == 0:
                p.id, p.joined_at = int(args[3], 16), t
                p.ids.add(p.id)
                self.join_times.append(a["took"])
                a["roster"] = [int(x.split(":")[0], 16) for x in args[4:]]
        elif word == "NOTFOUND":
            p.attempts.append({"start": p.searching, "end": t, "code": "NOTFOUND", "search": p.searching})
        elif word == "GAVEUP":
            p.over = True
        elif word == "FREEZE":
            self.froze[p.slot].append([t, t + int(args[0])])
            p.frozen_until = t + int(args[0])
        elif word == "THAW":
            self.froze[p.slot][-1][1] = t
            p.frozen_until = 0
        elif word == "ADMIT":
            self.admitted.append((t, int(args[0], 16)))
        elif word == "ROSTER":
            p.roster = (int(args[0]), {int(x.split(":")[0], 16): x.split(":")[1] for x in args[1:]})
        elif word == "GOTT":
            p.heard.add((int(args[0]), int(args[1], 16)))
        elif word == "GOTA":
            p.heard_all.add((int(args[0]), int(args[1], 16)))
        elif word == "DUMP":
            p.dump.append(text[5:])
        elif word == "LOST":
            host = self.at[0]
            if host.alive:
                self.violate("session-lost", f"{p.name} lost a host which is there")
            p.left_at = p.left_at or t
        elif word in ("DUPID", "DUPNAME"):
            self.violate("duplicate", f"{p.name}: {text}")
        elif word in ("MISMATCH", "AGAIN", "STRANGER"):
            self.violate("events", f"{p.name}: {text}")
        elif word == "SLOW":
            self.notes["slow " + args[0]] += 1
            if int(args[1]) > 1500:
                self.violate("blocked", f"{p.name}: {text}")
        if word in ("JOINED", "LEFT") and p.slot == 0:
            listed = set(self.host_count[-1][1])
            (listed.add if word == "JOINED" else listed.discard)(int(args[0], 16))
            self.host_count.append((t, listed))
        if word == "LEFT":
            q = self.owner_of(int(args[0], 16))
            # An ID of an attempt which failed on the joiner's side may well go.
            if q and q.alive and q.id == int(args[0], 16) and not self.closing:
                self.violate("left-alive", f"{p.name} reports that {q.name} left, but it is there",
                             frozen=self.during(self.froze[q.slot], t - 9000, t),
                             unplugged=self.during(self.cable(q.slot) + self.cable(p.slot), t - 45000, t))

    def pump(self, until):
        while True:
            t = now()
            due = [x for x in self.timers if x[0] <= t]
            self.timers = [x for x in self.timers if x[0] > t]
            for _, action in sorted(due, key=lambda x: x[0]):
                action()
            limit = min([until] + [x[0] for x in self.timers])
            if t >= until:
                return
            for key, _ in self.selector.select(max(0, limit - now()) / 1000):
                self.read(key.data)

    # ---- events
    def unplug(self, slot, ms):
        self.arena.cable(slot, False)
        span = [now(), None]
        self.cut[slot].append(span)

        def restore():
            if span[1] is None:
                self.arena.cable(slot, True)
                span[1] = now()
                self.write(f"--- cable of {slot} is back")
        self.timers.append((span[0] + ms, restore))

    def apply(self, op, slot, arg=None):
        p = self.at.get(slot)
        self.stats[op] += 1
        self.write(f"--- {op} {slot}{'' if arg is None else ' ' + str(arg)}")
        if op == "join":
            if p and p.alive:
                self.stats["skipped"] += 1
            elif p and p.died is None:
                self.wanted.add(slot)
            else:
                self.start(slot)
        elif op == "leave":
            self.wanted.discard(slot)
            if p and p.alive:
                p.left_at, p.how = now(), "leave"
                p.tell("close")
        elif op == "crash":
            self.wanted.discard(slot)
            if p and p.died is None:
                if p.left_at is None:
                    p.how = "crash"
                    p.died = now()
                    p.proc.kill()
                    p.proc.wait()
        elif op == "freeze":
            if p and p.alive:
                p.tell(f"freeze {arg}")
        elif op == "unplug":
            if not any(e is None for _, e in self.cut[slot]):
                self.unplug(slot, arg)
        elif op == "wait":
            pass
        else:
            raise ValueError(op)

    # ---- the check
    def look(self):
        """One round. Returns what is wrong at the moment."""
        self.nonce += 1
        for p in self.at.values():
            if p.alive:
                p.tell(f"check {self.nonce}")
        self.pump(now() + 220)
        wrong = {}
        live = [p for p in self.at.values() if p.present]
        t = now()
        for p in self.at.values():
            if p.alive and not p.present and not p.over:
                wrong[("joining", p.name)] = {}
        ids = {p.id: p for p in live}
        for a in live:
            if a.roster is None or a.roster[0] != self.nonce:
                wrong[("silent", a.name)] = {"for": t - a.last_word}
                continue
            names = collections.Counter(a.roster[1].values())
            for name, count in names.items():
                if count > 1:
                    wrong[("duplicate", a.name, name)] = {}
            for b in live:
                if a is b:
                    continue
                if b.id not in a.roster[1]:
                    wrong[("missing", a.name, b.name)] = {}
                elif a.id in (b.roster[1] if b.roster else {}):
                    if (self.nonce, a.id) not in b.heard:
                        wrong[("deaf", a.name, b.name)] = {}
                    if (self.nonce, a.id) not in b.heard_all:
                        wrong[("deaf-broadcast", a.name, b.name)] = {}
            for i, name in a.roster[1].items():
                if i in ids:
                    continue
                q = self.owner_of(i)
                if q is None:                  # its process ended before it could tell us
                    slot = 0 if name == "Host" else LOCAL if name == "Local" else int(name[1:])
                    past = [x for x in self.players if x.slot == slot and x.died]
                    age = t - max([x.died for x in past], default=0)
                    if age > GHOST or self.long:
                        wrong[("ghost-unknown", a.name, name)] = {"age": age}
                elif q.how == "crash":
                    if t - q.died > GHOST or self.long:
                        wrong[("ghost-crashed", a.name, name)] = {"age": t - q.died}
                elif t - (q.left_at or q.died or 0) > 1500 or self.long:
                    wrong[("ghost-left", a.name, name)] = {"age": t - (q.left_at or q.died or 0), "id": f"{i:x}"}
        return wrong

    def context(self, key, info):
        """What was going on when it went wrong. Used to tell causes apart."""
        tags = {}
        slot_of = {p.name: p for p in self.at.values()}
        a = slot_of.get(key[1])
        if key[0] in ("missing", "deaf", "deaf-broadcast") and a:
            b = slot_of[key[2]]
            late = b.joined_at or 0
            tags["seen_from"] = "host" if a.slot == 0 else "guest"
            tags["later"] = "subject" if (b.joined_at or 0) > (a.joined_at or 0) else "observer"
            window = (min(late, b.attempts[-1]["start"]) if b.attempts else late, late + 1500)
            tags["observer_unplugged"] = self.during(self.cable(a.slot), *window)
            tags["subject_unplugged"] = self.during(self.cable(b.slot), *window)
            tags["host_unplugged"] = self.during(self.cut[0], *window)
            tags["observer_frozen"] = self.during(self.froze[a.slot], *window)
            tags["host_frozen"] = self.during(self.froze[0], *window)
            tags["same_address_before"] = any(
                q.slot == b.slot and q is not b and q.died and (a.joined_at or 0) < q.died for q in self.players)
        if key[0] == "ghost-left" and a:
            q = self.owner_of(int(info["id"], 16))
            if q and q.left_at:
                last = a.attempts[-1] if a.attempts else {"start": 0, "end": 0}
                tags["left_while_observer_joined"] = last["start"] - 200 <= q.left_at <= (last["end"] or 0) + 300
                tags["observer_unplugged"] = self.during(self.cable(a.slot), q.left_at - 500, q.left_at + 1500)
                tags["leaver_unplugged"] = self.during(self.cable(q.slot), q.left_at - 500, q.left_at + 1500)
                tags["host_unplugged"] = self.during(self.cut[0], q.left_at - 500, q.left_at + 1500)
                tags["observer_frozen"] = self.during(self.froze[a.slot], q.left_at - 500, q.left_at + 1500)
                tags["leaver_frozen_recently"] = self.during(self.froze[q.slot], q.left_at - 3000, q.left_at)
        return tags

    def settle(self):
        self.timers = []
        for slot, spans in self.cut.items():
            for span in spans:
                if span[1] is None:
                    self.arena.cable(slot, True)
                    span[1] = now()
                    self.write(f"--- cable of {slot} is back (settling)")
        self.write("--- settling")
        calm = now()
        any_cut = any(s for s in self.cut.values())
        if self.long:
            dead = [p.died for p in self.players if p.how == "crash" and p.died]
            if dead:
                until = max(dead) + 65500
                while now() < until:
                    self.pump(min(until, now() + 1000))
        limit = None
        while True:
            wrong = self.look()
            t = now()
            if not wrong and not self.wanted:
                self.stats["settled_ms"] = t - calm
                break
            # Joining takes as long as it takes. Then a grace period, longer when TCP has to recover.
            busy = any(k[0] == "joining" for k in wrong) or self.wanted or any(p.frozen_until > t for p in self.at.values() if p.alive)
            if busy and t - calm < 45000:
                limit = None
                self.pump(now() + 100)
                continue
            if limit is None:
                cuts = [s[1] - s[0] for spans in self.cut.values() for s in spans]
                last = max([s[1] for spans in self.cut.values() for s in spans], default=0)
                limit = max(t + 3500, last + 5000 + 2 * max(cuts, default=0)) if any_cut else t + 3500
            if t > limit:
                self.explain(wrong)
                break
            self.pump(now() + 150)

    def explain(self, wrong):
        for key, info in sorted(wrong.items()):
            tags = self.context(key, info)
            # A message to or from a PC without a cable cannot arrive. A minute's ghost is all one can ask.
            if key[0] == "ghost-left" and info.get("age", 0) < GHOST and (
                    tags.get("observer_unplugged") or tags.get("leaver_unplugged")):
                self.notes["ghost of one who left while a cable was out"] += 1
                continue
            self.violate(key[0], " ".join(key[1:]) + (f" {info}" if info else ""), **tags)
        for p in self.at.values():
            if p.alive:
                p.dump = []
                p.tell("dump")
        self.pump(now() + 300)
        for p in self.at.values():
            if p.alive:
                for line in p.dump:
                    self.log.append(f"        {p.name:5s} | {line}")
        if self.observe and any(v["kind"] in ("missing", "deaf", "ghost-left", "duplicate") for v in self.violations):
            start = now()
            while now() - start < self.observe * 1000:
                self.pump(now() + 1000)
                wrong = self.look()
                if not wrong:
                    self.write(f"--- healed after {now() - start} ms more")
                    self.stats["healed_ms"] = now() - start
                    return
            self.write(f"--- still wrong after {self.observe} s more: {sorted(wrong)}")
            self.stats["not_healed"] = 1

    def judge(self):
        """Join attempts which failed although the host was there and had room."""
        crashes = [p for p in self.players if p.how == "crash" and p.died]
        for p in self.players:
            for a in p.attempts:
                self.stats["attempts"] += 1
                if a["code"] == 0:
                    self.stats["joined"] += 1
                    continue
                start, end = a["start"], a["end"] or p.died or now()
                if a["code"] is None:      # crashed, left or still at it
                    self.stats["cut short"] += 1
                    continue
                if a["code"] == "NOTFOUND":
                    start = a["search"]
                code = CODES.get(a["code"], a["code"])
                if self.during(self.froze[0], start - 300, end):
                    self.stats[f"{code} host frozen"] += 1
                    continue
                if (self.during(self.froze[p.slot], start - 100, end)
                        or self.during(self.cable(p.slot), start - 1500, end)
                        or p.slot != LOCAL and self.during(self.cut[0], start - 1500, end)):
                    self.stats[f"{code} joiner frozen or unplugged"] += 1
                    continue
                before = [q.died for q in crashes if q.slot == p.slot and q.died <= start]
                thaw = [e for _, e in self.froze[0] if e and e <= start]
                quiet = max(before + ([max(thaw)] if thaw and before and max(thaw) > max(before) else []), default=None)
                if code == "FULL" and quiet is not None and start - quiet <= QUIET + 300:
                    self.stats["FULL just after its crash (by design)"] += 1
                    continue
                # It died without a cable. Its PC delivers its last words when the cable is back, or as long
                # again later, since TCP doubles its pauses. Until then the host takes it for alive.
                late = [2 * e - b for b, e in self.cable(p.slot) + self.cut[0]
                        if e and e <= start and any(b - 300 <= d <= e for d in before)]
                if code == "FULL" and late and start - max(late) <= QUIET + 300:
                    self.stats["FULL after late last words (by design)"] += 1
                    continue
                # Who was in from shortly before the attempt until its end.
                counts = [c for t, c in self.host_count if t <= start - 300][-1:] + [
                    c for t, c in self.host_count if start - 300 <= t <= end]
                # Its own ghost does not count: it may take that place back.
                others = max((sum(1 for i in c if getattr(self.owner_of(i), "slot", None) != p.slot) for c in counts),
                             default=0)
                if code == "FULL" and others >= self.options["max"]:
                    self.stats["FULL and it was"] += 1
                    continue
                if code == "FULL" and max(map(len, counts), default=0) >= self.options["max"]:
                    self.violate("join-failed", f"{p.name} attempt at {start - self.t0}: its own ghost has the last place, "
                                 f"{start - quiet if quiet else None} ms after its crash", code=code, own_ghost=True)
                    continue
                # Who held the door meanwhile?
                doorway = []
                for q in self.players:
                    if q is p:
                        continue
                    for b in q.attempts:
                        b_end = b["end"] or q.died or now()
                        if b["code"] != 0 and b["start"] < end and b_end > start - 5500:
                            why = ("crashed" if q.how == "crash" and b["code"] is None else "left" if b["code"] is None
                                   else "frozen" if self.during(self.froze[q.slot], b["start"], b_end)
                                   else "unplugged" if self.during(self.cable(q.slot), b["start"], b_end)
                                   else "failed")
                            doorway.append(why)
                        elif b["code"] == 0 and b["start"] < end and b["end"] > start - 200 and (
                                b["took"] > 1000):
                            doorway.append("slow")
                silent = sum(1 for q in crashes if start - 5000 <= q.died <= end)
                self.violate("join-failed", f"{p.name} attempt at {start - self.t0} ended with {code} "
                             f"after {end - start} ms", code=code, doorway=sorted(set(doorway)),
                             recently_dead=silent, after_host_freeze=bool(thaw and start - max(thaw) < 6000))

    def run(self):
        prefix = f"opendplay-storm-{self.arena.number}-"
        with self.selector, tempfile.TemporaryDirectory(prefix=prefix, dir=self.scratch) as work:
            self.errors = os.path.join(work, "stderr")
            return self._run()

    def _run(self):
        try:
            self.arena.forget()
            host = self.start(0)
            start = now()
            while host.id is None and now() - start < 5000:
                self.pump(now() + 20)
            if host.id is None:
                self.violate("host", "could not host")
                return self.result()
            self.t0 = now()
            self.log = []
            for at, op, slot, *arg in self.events:
                self.pump(self.t0 + at)
                self.apply(op, slot, *arg)
            self.pump(self.t0 + (self.events[-1][0] if self.events else 0) + 300)
            self.settle()
            self.judge()
            # Everybody leaves, the host last or, now and then, first.
            self.closing = True
            order = [p for p in self.at.values() if p.alive]
            if self.nonce % 3 == 0:
                order = order[:1]
                self.at[0].left_at, self.at[0].how = now(), "leave"
                self.at[0].tell("close")
                start = now()
                while any(p.present for p in self.at.values()) and now() - start < 4000:
                    self.pump(now() + 50)
                for p in self.at.values():
                    if p.present and p.id in [i for i in p.ids] and self.knows_host(p):
                        self.violate("host-left", f"{p.name} did not notice that the host closed the game")
                order = [p for p in self.at.values() if p.alive]
            for p in reversed(order):
                p.left_at, p.how = now(), "leave"
                p.tell("close")
            start = now()
            while any(p.died is None for p in self.players) and now() - start < 12000:
                self.pump(now() + 30)
            for p in self.players:
                if p.died is None:
                    self.violate("hang", f"{p.name} did not close")
        finally:
            for p in self.players:
                if p.proc.poll() is None:
                    p.how = p.how or "crash"
                    p.proc.kill()
                    p.proc.wait()
            for slot, spans in self.cut.items():
                if any(s[1] is None for s in spans):
                    self.arena.cable(slot, True)
        return self.result()

    def knows_host(self, p):
        return p.roster is not None and self.at[0].id in p.roster[1]

    def result(self):
        return {"label": self.label, "version": self.version, "violations": self.violations,
                "stats": dict(self.stats), "notes": dict(self.notes), "events": len(self.events),
                "slowest": max(self.join_times, default=0), "joins": len(self.join_times),
                "over_2500": sum(1 for x in self.join_times if x > 2500), "ms": now() - self.t0}


def kinds(result):
    return sorted({signature(v) for v in result["violations"]})


def signature(v):
    keep = {k: x for k, x in v["tags"].items() if x not in (False, 0, [], None)}
    return v["kind"] + (" " + ",".join(f"{k}={x}" for k, x in sorted(keep.items())) if keep else "")


def one(arena, version, options, events, label, args, out):
    storm = Storm(arena, version, options, events, label, long=getattr(args, "long", False),
                  observe=getattr(args, "observe", 0))
    result = storm.run()
    if result["violations"]:
        note = f"{label} {version}: " + "; ".join(kinds(result))
        with open(os.path.join(out, f"{label.replace('/', '-')}-{version}.txt"), "w") as f:
            f.write(to_text(options, events, note))
            f.write("\n".join("# " + line for line in storm.log) + "\n")
    return result, storm


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=["run", "replay", "minimise", "show", "summary"])
    parser.add_argument("files", nargs="*")
    parser.add_argument("--version", default="new", help="the NAME given to build.sh")
    parser.add_argument("--arena", type=int, default=0, help="number of the private network, for parallel runs")
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--step", type=int, default=1)
    parser.add_argument("--minutes", type=float, default=5)
    parser.add_argument("--profile", default="mix", choices=["mix", "nocable", "slots", "long"])
    parser.add_argument("--times", type=int, default=1)
    parser.add_argument("--observe", type=int, default=0, help="seconds to watch whether a fault heals")
    parser.add_argument("--long", action="store_true", help="let dead players time out, then allow no ghosts")
    parser.add_argument("--out", default=os.path.join(HERE, "logs"))
    parser.add_argument("--verbose", "-v", action="store_true")
    args = parser.parse_args()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))

    if args.command == "summary":
        return summary(args.files)
    if args.command == "show":
        print(to_text(*generate(args.seed, args.profile)), end="")
        return 0
    os.makedirs(args.out, exist_ok=True)
    arena = Arena(args.arena)
    bad = 0
    try:
        if args.command == "run":
            args.long = args.long or args.profile == "long"
            end = now() + int(args.minutes * 60000)
            seed = args.seed
            with open(os.path.join(args.out, f"results-{args.version}-{args.profile}-{args.arena}.jsonl"), "a") as f:
                while now() < end:
                    options, events = generate(seed, args.profile)
                    result, _ = one(arena, args.version, options, events, f"{args.profile}/{seed}", args, args.out)
                    f.write(json.dumps(result) + "\n")
                    f.flush()
                    print(f"seed {seed} {args.profile} {args.version}: {len(events)} events, {result['joins']} joins, "
                          f"{result['ms'] / 1000:.0f} s, "
                          + ("FAILED " + " | ".join(kinds(result)) if result["violations"] else "ok"), flush=True)
                    bad += bool(result["violations"])
                    seed += args.step
        elif args.command == "replay":
            for name in args.files:
                options, events = from_text(open(name).read())
                label = "replay-" + os.path.splitext(os.path.basename(name))[0]
                for i in range(args.times):
                    result, storm = one(arena, args.version, options, events, f"{label}-{i}", args, args.out)
                    bad += bool(result["violations"])
                    if args.verbose:
                        print("\n".join(storm.log))
                    healed = result["stats"].get("healed_ms")
                    print(f"{os.path.basename(name)} {args.version} #{i}: "
                          + ("FAILED " + " | ".join(kinds(result)) if result["violations"] else "ok")
                          + (f" (healed after {healed} ms)" if healed else "")
                          + (f" (not healed in {args.observe} s)" if result["stats"].get("not_healed") else ""),
                          flush=True)
        else:
            minimise(arena, args)
    finally:
        arena.teardown()
    return 1 if bad else 0


def minimise(arena, args):
    """Drop events while a failure of the same kind remains (ddmin)."""
    options, events = from_text(open(args.files[0]).read())

    def fails(some):
        for i in range(args.times):
            result, _ = one(arena, args.version, options, some, f"minimise-{args.arena}", args, args.out)
            found = {v["kind"] for v in result["violations"]}
            if found & target:
                return True
        return False

    result, _ = one(arena, args.version, options, events, f"minimise-{args.arena}", args, args.out)
    target = {v["kind"] for v in result["violations"]}
    print("target:", target, flush=True)
    if not target:
        return
    size = max(1, len(events) // 2)
    while size:
        i, shrunk = 0, False
        while i < len(events):
            candidate = events[:i] + events[i + size:]
            if candidate and fails(candidate):
                events, shrunk = candidate, True
                print(f"{len(events)} events left", flush=True)
            else:
                i += size
        size = size // 2 if size > 1 else (1 if shrunk else 0)
    print(to_text(options, events, f"minimised from {args.files[0]}: {sorted(target)}"), end="")


def summary(files):
    totals, found, notes, stats = collections.Counter(), collections.Counter(), collections.Counter(), collections.Counter()
    example = {}
    slow = 0
    for name in files:
        for line in open(name):
            r = json.loads(line)
            totals["storms"] += 1
            totals["events"] += r["events"]
            totals["joins"] += r["joins"]
            totals["joins over 2.5 s"] += r["over_2500"]
            totals["storms with a violation"] += bool(r["violations"])
            slow = max(slow, r["slowest"])
            for s in kinds(r):
                found[s] += 1
                example.setdefault(s, r["label"])
            for k in {v["kind"] for v in r["violations"]}:
                totals[f"  storms with {k}"] += 1
            notes.update(r["notes"])
            stats.update({k: v for k, v in r["stats"].items() if not k.endswith("_ms")})
    for k, v in totals.items():
        print(f"{v:7d} {k}")
    print(f"{slow:7d} ms, slowest join")
    print("events and joins:", dict(stats))
    print("notes:", dict(notes))
    for s, n in found.most_common():
        print(f"{n:5d}x {s}   e.g. {example[s]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
