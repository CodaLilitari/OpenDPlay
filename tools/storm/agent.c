/* One player of the storm test, in its own process and network namespace.
 * storm.py starts it, sends it one-line commands and reads what it says.
 *
 *   agent NETNS host|guest NAME ADDRESS MAX FRAME_MS TRAFFIC_MS ATTEMPTS GAP_MS BROWSE_MS
 *
 * SOURCE names the library version to compile in. The internals are only read,
 * to say what a player knows when something is wrong. */
#define _GNU_SOURCE
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/prctl.h>

/* For a copy of the library with trace lines in it. */
static void say(const char* format, ...) __attribute__((unused, format(printf, 1, 2)));

#include SOURCE

static const uint8_t app[16] = {
    0x71,0x3c,0x5e,0x90,0x4f,0x1a,0x2c,0x4e,0x8d,0x31,0x6a,0x27,0xb0,0xf4,0x93,0x5d
};

static uint64_t ms64(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + ts.tv_nsec / 1000000;
}

static void say(const char* format, ...)
{
    char line[8192];
    int n = snprintf(line, sizeof(line), "%llu ", (unsigned long long)ms64());
    va_list args;
    va_start(args, format);
    n += vsnprintf(line + n, sizeof(line) - n - 1, format, args);
    va_end(args);
    if (n > (int)sizeof(line) - 2) n = sizeof(line) - 2;
    line[n++] = '\n';
    for (int done = 0; done < n;)
    {
        int k = (int)write(1, line + done, n - done);
        if (k <= 0) _exit(7);
        done += k;
    }
}

/* Nothing in this interface may block, except odp_close for its 150 ms. */
#define TIMED(name, call) __extension__ ({ \
    uint64_t begin_ = ms64(); \
    __typeof__(call) result_ = (call); \
    uint64_t took_ = ms64() - begin_; \
    if (took_ > 500) say("SLOW %s %llu", name, (unsigned long long)took_); \
    result_; })

static void narrow(char out[33], const uint16_t* in)
{
    int i = 0;
    for (; i < 32 && in[i]; ++i) out[i] = (char)in[i];
    out[i] = 0;
}

static int text_roster(odp_context* s, char* out, size_t size)
{
    odp_player list[DP_RECORDS];
    size_t n = odp_players(s, list, DP_RECORDS), pos = 0;
    out[0] = 0;
    for (size_t i = 0; i < n; ++i)
    {
        char name[33];
        narrow(name, list[i].name);
        pos += snprintf(out + pos, size - pos, " %x:%s", list[i].id, name);
    }
    return (int)n;
}

static void dump(odp_context* s)
{
    uint32_t now = now_ms();
    say("DUMP me system=%x player=%x host=%x joining=%x pending=%u lost=%d", s->systemId, s->playerId,
        s->hostId, s->joiningId, (unsigned)s->pendingCount, s->bLost);
    for (int i = 0; i < DP_RECORDS; ++i)
    {
        tDpPlayer* p = &s->players[i];
        if (!p->player.id) continue;
        char name[33], ip[32];
        narrow(name, p->player.name);
        inet_ntop(AF_INET, &p->address.ip, ip, sizeof(ip));
        say("DUMP rec %d id=%x owner=%x %s %s:%u/%u heard=%dms waiting=%llx reserved=%x"
#ifndef OLD
            " roster=%d silent=%d"
#endif
            , i, p->player.id, p->owner, is_machine(p) ? "(machine)" : name, ip,
            p->address.tcp, p->address.udp, (int)(now - p->seen), (unsigned long long)p->waiting, p->reserved
#ifndef OLD
            , p->bRoster, p->bSilent
#endif
            );
    }
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < DP_STREAMS; ++i)
        {
            tDpStream* st = k ? &s->tx[i] : &s->rx[i];
            if (st->fd == DP_INVALID_SOCKET) continue;
            char ip[32];
            inet_ntop(AF_INET, &st->address.ip, ip, sizeof(ip));
            say("DUMP %s %d %s:%u used=%u connecting=%d idle=%dms", k ? "tx" : "rx", i, ip, st->address.tcp,
                (unsigned)st->used, st->bConnecting, (int)(now - st->activity));
        }
    say("DUMP end");
}

/* What the events so far add up to must be what odp_players says. */
static uint32_t known[DP_RECORDS * 2];
static int numKnown;

static void learn(odp_context* s)
{
    odp_player list[DP_RECORDS];
    size_t n = odp_players(s, list, DP_RECORDS);
    numKnown = 0;
    for (size_t i = 0; i < n; ++i) known[numKnown++] = list[i].id;
}

static int find_known(uint32_t id)
{
    for (int i = 0; i < numKnown; ++i)
        if (known[i] == id) return i;
    return -1;
}

static void audit(odp_context* s)
{
    odp_player list[DP_RECORDS];
    size_t n = odp_players(s, list, DP_RECORDS);
    int bad = (int)n != numKnown;
    for (size_t i = 0; i < n; ++i)
    {
        if (find_known(list[i].id) < 0) bad = 1;
        for (size_t j = 0; j < i; ++j)
        {
            if (list[i].id == list[j].id) say("DUPID %x", list[i].id);
            if (!memcmp(list[i].name, list[j].name, sizeof(list[i].name)))
            {
                char name[33];
                narrow(name, list[i].name);
                say("DUPNAME %s %x %x", name, list[j].id, list[i].id);
            }
        }
    }
    if (bad)
    {
        char text[4096];
        int count = text_roster(s, text, sizeof(text));
        say("MISMATCH events=%d players=%d%s", numKnown, count, text);
        learn(s);
    }
}

static void check(odp_context* s, unsigned nonce)
{
    char text[4096], packet[64];
    odp_player list[DP_RECORDS];
    size_t n = odp_players(s, list, DP_RECORDS);
    text_roster(s, text, sizeof(text));
    int size = snprintf(packet, sizeof(packet), "T%u", nonce);
    for (size_t i = 0; i < n; ++i)
        if (list[i].id != s->playerId)
            TIMED("send", odp_send(s, list[i].id, packet, size));
    size = snprintf(packet, sizeof(packet), "A%u", nonce);
    TIMED("send", odp_send(s, ODP_ALL_PLAYERS, packet, size));
    say("ROSTER %u%s", nonce, text);
}

enum { SEARCH, JOINING, IN, PAUSE, OUT };

int main(int argc, char** argv)
{
    if (argc != 11) return 2;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    char path[128];
    snprintf(path, sizeof(path), "/var/run/netns/%s", argv[1]);
    int ns = open(path, O_RDONLY);
    if (ns < 0 || setns(ns, CLONE_NEWNET)) { perror("setns"); return 2; }
    close(ns);
    fcntl(0, F_SETFL, O_NONBLOCK);
    int host = !strcmp(argv[2], "host");
    const char* address = argv[4];
    unsigned max = atoi(argv[5]), frame = atoi(argv[6]), traffic = atoi(argv[7]);
    int attempts = atoi(argv[8]);
    unsigned gap = atoi(argv[9]), browse = atoi(argv[10]);
    uint16_t name[32] = {0};
    for (int i = 0; argv[3][i] && i < 31; ++i) name[i] = (uint8_t)argv[3][i];

    odp_session game = {.name = {'S','t','o','r','m',0}, .max_players = max};
    memcpy(game.application, app, sizeof(app));
    odp_context* s = odp_create();
    uint32_t id = 0, oldSystem = 0, oldPlayer = 0, oldJoining = 0;
    int state = SEARCH, tries = 0, searches = 0;
    uint64_t since = ms64(), lastSent = 0, listed = 0;
    if (host)
    {
        int status = odp_host(s, &game, NULL, name, &id);
        if (status) { say("HOSTFAIL %d", status); return 3; }
        state = IN;
        learn(s);
        say("HOSTING %x", id);
    }
    else say("SEARCH");

    char input[1024];
    size_t used = 0;
    for (;;)
    {
        uint64_t frameStart = ms64();
        int n = (int)read(0, input + used, sizeof(input) - 1 - used);
        if (!n) return 0; /* the driver is gone */
        if (n > 0) used += n;
        char* end;
        while ((end = memchr(input, '\n', used)))
        {
            *end = 0;
            char word[32] = "";
            unsigned arg = 0;
            sscanf(input, "%31s %u", word, &arg);
            size_t len = end + 1 - input;
            memmove(input, input + len, used - len);
            used -= len;
            if (!strcmp(word, "freeze"))
            {
                say("FREEZE %u", arg);
                uint64_t until = ms64() + arg;
                while (ms64() < until) poll(NULL, 0, (int)(until - ms64()));
                say("THAW");
            }
            else if (!strcmp(word, "close"))
            {
                uint64_t t = ms64();
                if (s) odp_close(s);
                say("CLOSED %llu", (unsigned long long)(ms64() - t));
                return 0;
            }
            else if (!strcmp(word, "check"))
            {
                if (state == IN) check(s, arg);
                else say("STATE %d", state);
            }
            else if (!strcmp(word, "dump") && s) dump(s);
        }

        if (state == PAUSE && ms64() - since >= gap)
        {
            s = odp_create();
            state = SEARCH;
            since = ms64();
            say("SEARCH");
        }
        if (state == SEARCH)
        {
            odp_session found;
            int status = TIMED("find", odp_find(s, address, app, &found));
            /* People look at the list for a while before they join. */
            if (status != 1) listed = 0;
            else if (!listed) listed = ms64();
            if (status == 1 && ms64() - listed < browse) {}
            else if (status == 1)
            {
                uint64_t took = ms64() - since;
                since = ms64();
                oldSystem = oldPlayer = 0;
                listed = 0;
                say("START %d found=%llu listed=%u/%u tcp=%u udp=%u", ++tries, (unsigned long long)took,
                    found.num_players, found.max_players, s->local.tcp, s->local.udp);
                status = TIMED("start", odp_join_start(s, found.instance, NULL, name));
                if (status == ODP_OK) state = JOINING;
                else
                {
                    say("RESULT %d %d 0", tries, status);
                    state = PAUSE;
                }
            }
            else if (status < 0 || ms64() - since > 9000 + browse)
            {
                say("NOTFOUND %d", status);
                state = PAUSE;
            }
            if (state == PAUSE)
            {
                odp_close(s);
                s = NULL;
                since = ms64();
                if (tries >= attempts || (status != ODP_E_FULL && ++searches >= attempts)) { say("GAVEUP"); state = OUT; }
            }
        }
        else if (state == JOINING)
        {
            int status = TIMED("join", odp_join_poll(s, &id));
            if (s->systemId != oldSystem || s->playerId != oldPlayer)
            {
                oldSystem = s->systemId;
                oldPlayer = s->playerId;
                say("IDS %x %x", oldSystem, oldPlayer);
            }
            if (status == ODP_OK)
            {
                char text[4096];
                state = IN;
                learn(s);
                text_roster(s, text, sizeof(text));
                say("RESULT %d 0 %llu %x%s", tries, (unsigned long long)(ms64() - since), id, text);
                audit(s);
            }
            else if (status != ODP_PENDING)
            {
                say("RESULT %d %d %llu", tries, status, (unsigned long long)(ms64() - since));
                odp_close(s);
                s = NULL;
                since = ms64();
                state = PAUSE;
                if (tries >= attempts) { say("GAVEUP"); state = OUT; }
            }
        }
        if (state == IN)
        {
            odp_event e;
            odp_event_kind kind;
            int changed = 0, lost = 0;
            while ((kind = TIMED("poll", odp_poll(s, &e))) != ODP_IDLE)
            {
                if (kind == ODP_PLAYER_JOINED)
                {
                    say("JOINED %x", e.player);
                    if (find_known(e.player) >= 0) say("AGAIN %x", e.player);
                    else if (numKnown < DP_RECORDS * 2) known[numKnown++] = e.player;
                    changed = 1;
                }
                if (kind == ODP_PLAYER_LEFT)
                {
                    say("LEFT %x", e.player);
                    int i = find_known(e.player);
                    if (i < 0) say("STRANGER %x", e.player);
                    else known[i] = known[--numKnown];
                    changed = 1;
                }
                if (kind == ODP_SESSION_LOST) { say("LOST %x", e.player); lost = 1; }
                if (kind == ODP_DATA && e.size > 1 && e.size < 16 && (e.data[0] == 'T' || e.data[0] == 'A'))
                    say("GOT%c %.*s %x", e.data[0], (int)e.size - 1, (char*)e.data + 1, e.player);
            }
            if (changed) audit(s);
            if (host && s->joiningId != oldJoining)
                say("ADMIT %x", oldJoining = s->joiningId);
            if (lost)
            {
                odp_close(s);
                return 0;
            }
            if (traffic && ms64() - lastSent >= traffic)
            {
                static const char noise[60] = "Bposition, orientation and so on";
                lastSent = ms64();
                TIMED("send", odp_send(s, ODP_ALL_PLAYERS, noise, sizeof(noise)));
            }
        }
        uint64_t spent = ms64() - frameStart;
        if (spent < frame) poll(NULL, 0, (int)(frame - spent));
    }
}
