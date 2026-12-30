/* Random sessions. Guests join, leave, crash at any moment, stop polling and
 * lose their network, and so does the host. In half of the sessions it takes
 * a few frames until a connection is there, as between two real machines. When
 * it is over, all who are left must list exactly the same players.
 *
 * Time is simulated, so that two minutes take a fraction of a second. This
 * needs a loopback which delivers at once, as on Linux. Includes the source
 * privately to end a peer the way a crash does.
 *
 * opendplay_random [FIRST_SEED [RUNS]] repeats a failure and tells its story.
 * See LICENSE, LICENSE-ADDENDUM.md and NOTICE. */
#define _POSIX_C_SOURCE 200809L
#define now_ms system_ms
#define sleep_ms system_sleep
#include "../src/socket_compat.h"
#undef now_ms
#undef sleep_ms

static uint32_t now = 1000;
static uint32_t now_ms(void) { return now; }
static void sleep_ms(unsigned ms) { now += ms; }

static int slow_poll(struct pollfd* p, int n, int ms);
#undef socket_poll
#define socket_poll slow_poll

#include "../src/opendplay.c"

#include <stdio.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "%s:%d: seed %u: %s\n", __FILE__, __LINE__, seed, #test); abort(); \
} } while (0)
#define TELL(...) do { if (bTell) { printf("%8.2f ", now / 1000.0); printf(__VA_ARGS__); } } while (0)

enum { NUM = 7, ABSENT = 0, SEARCHING, JOINING, PLAYING };

typedef struct sPeer
{
    odp_context* s;
    int state, bCut;
    uint32_t id, back, longest; /* away until then, longest absence of this session */
} tPeer;

static const uint8_t app[16] = {
    0x7a,0x20,0x5d,0x9c,0x4f,0x0a,0x2c,0x4e,0x8d,0x31,0x6a,0x27,0xb0,0xf4,0x93,0xc6
};
static tPeer peers[NUM]; /* the first one hosts */
static int count, bSlow, bTell, joins, timeouts, refusals, losses;
static unsigned seed, state;

static unsigned rnd(unsigned n)
{
    state = state * 1103515245u + 12345u;
    return (state >> 16 & 0x7fff) % n;
}

static int slow_poll(struct pollfd* p, int n, int ms)
{
    return bSlow && rnd(3) ? 0 : poll(p, n, ms);
}

static int is_away(const tPeer* p)
{
    return (int32_t)(p->back - now) > 0;
}

/* Each machine would use its first port. Here they share one address, so each
 * has a port of its own instead. A returning player gets the same one again. */
static void arrive(int i)
{
    odp_context* s = odp_create();
    CHECK(s);
    memset(&peers[i], 0, sizeof(peers[i]));
    peers[i].s = s;
    peers[i].back = now;
    peers[i].state = SEARCHING;
    s->local.version = DP_DIALECT;
    s->listener = bind_port(SOCK_STREAM, 2300 + i, 2300 + i, &s->local.tcp);
    s->datagram = bind_port(SOCK_DGRAM, 2350 + i, 2350 + i, &s->local.udp);
    CHECK(s->listener != DP_INVALID_SOCKET && s->datagram != DP_INVALID_SOCKET);
    CHECK(listen(s->listener, DP_STREAMS) == 0);
    TELL("%d starts\n", i);
}

static void go(int i, int bCrash)
{
    odp_context* s = peers[i].s;
    if (bCrash)
    {
        /* The system closes the sockets. Nobody is told. */
        for (int j = 0; j < DP_STREAMS; ++j) { drop(&s->rx[j]); drop(&s->tx[j]); }
        if (s->listener != DP_INVALID_SOCKET) socket_close(s->listener);
        if (s->datagram != DP_INVALID_SOCKET) socket_close(s->datagram);
        if (s->discovery != DP_INVALID_SOCKET) socket_close(s->discovery);
        free(s);
    }
    else odp_close(s);
    memset(&peers[i], 0, sizeof(peers[i]));
}

/* It stops polling. With a cut, its connections break and datagrams get lost. */
static void leave_for(int i, uint32_t ms, int bCut)
{
    tPeer* p = &peers[i];
    p->back = now + ms;
    if (ms > p->longest) p->longest = ms;
    if (!bCut || p->bCut) return;
    p->bCut = 1;
    for (int j = 0; j < DP_STREAMS; ++j)
    {
        /* As pump does when the system reports it. */
        tDpStream* out = &p->s->tx[j];
        if (out->fd != DP_INVALID_SOCKET) broken(p->s, out->address, out->used != 0);
        drop(out);
        drop(&p->s->rx[j]);
    }
    socket_close(p->s->listener);
    p->s->listener = DP_INVALID_SOCKET;
}

static void reconnect(tPeer* p)
{
    uint8_t data[64];
    p->bCut = 0;
    p->s->listener = bind_port(SOCK_STREAM, p->s->local.tcp, p->s->local.tcp, NULL);
    CHECK(p->s->listener != DP_INVALID_SOCKET && listen(p->s->listener, DP_STREAMS) == 0);
    while (recv(p->s->datagram, data, sizeof(data), 0) >= 0) {}
}

static void step(int i)
{
    static const uint16_t name[] = {'P',0};
    tPeer* p = &peers[i];
    odp_event e;
    odp_event_kind kind;
    if (!p->state || is_away(p)) return;
    if (p->bCut) reconnect(p);
    if (p->state == SEARCHING)
    {
        odp_session found;
        if (odp_find(p->s, "127.0.0.1", app, &found) != 1) return;
        if (odp_join_start(p->s, found.instance, NULL, name) == ODP_OK) p->state = JOINING;
        else go(i, 0);
        return;
    }
    if (p->state == JOINING)
    {
        int status = odp_join_poll(p->s, &p->id);
        if (status == ODP_PENDING) return;
        TELL("%d joined with %d as %x\n", i, status, (unsigned)p->id);
        if (status == ODP_OK) { p->state = PLAYING; ++joins; return; }
        if (status == ODP_E_TIMEOUT) ++timeouts;
        else ++refusals;
        go(i, 0);
        return;
    }
    while ((kind = odp_poll(p->s, &e)) != ODP_IDLE)
    {
        if (kind == ODP_PLAYER_JOINED) TELL("  %d sees %x arrive\n", i, (unsigned)e.player);
        if (kind == ODP_PLAYER_LEFT) TELL("  %d sees %x leave\n", i, (unsigned)e.player);
        if (kind != ODP_SESSION_LOST) continue;
        TELL("%d lost the session\n", i);
        /* Only after an absence. A short one is enough during a join. */
        CHECK(i && (p->longest >= DP_QUIET || peers[0].longest >= DP_QUIET));
        ++losses;
        go(i, 0);
        return;
    }
    if (!rnd(5)) odp_send(p->s, ODP_ALL_PLAYERS, "tick", 4);
}

static void play(uint32_t ms, uint32_t tick)
{
    for (uint32_t end = now + ms; (int32_t)(end - now) > 0; now += tick)
        for (int i = 0, first = (int)rnd(count); i < count; ++i) step((first + i) % count);
}

static void act(void)
{
    int i = rnd(count);
    unsigned what = rnd(12);
    if (!peers[i].state)
    {
        arrive(i);
        if (rnd(3)) return;
        play(rnd(120), 10); /* at any point of the join */
        if (!peers[i].state) return;
        TELL("%d dies on arrival\n", i);
        go(i, 1);
        if (rnd(2)) arrive(i);
        return;
    }
    if (is_away(&peers[i])) return;
    if (!i || what < 6)
    {
        /* The host is never away for a minute. Everybody would be right to go. */
        uint32_t ms = 100 + rnd(rnd(3) ? 9000 : i ? 32000 : 20000) * (i && !rnd(8) ? 3 : 1);
        int bCut = what & 1 && peers[i].state == PLAYING;
        TELL("%d is %s for %u ms\n", i, bCut ? "cut off" : "busy", (unsigned)ms);
        leave_for(i, ms, bCut);
        return;
    }
    TELL("%d %s (%x)\n", i, what < 9 ? "crashes" : "leaves", (unsigned)peers[i].id);
    go(i, what < 9);
    if (rnd(2)) return;
    play(rnd(5000), 10);
    if (!peers[i].state) arrive(i);
}

static int lists(const tPeer* p, uint32_t id)
{
    odp_player list[ODP_MAX_PLAYERS];
    size_t n = odp_players(p->s, list, ODP_MAX_PLAYERS);
    while (n--) if (list[n].id == id) return 1;
    return 0;
}

static void run(void)
{
    static const uint16_t name[] = {'H',0};
    odp_session game = {.name = {'R',0}};
    state = seed * 7919u;
    count = 3 + rnd(NUM - 2);
    bSlow = rnd(2);
    game.max_players = count - rnd(2);
    memcpy(game.application, app, sizeof(app));
    memset(peers, 0, sizeof(peers));
    peers[0].s = odp_create();
    peers[0].back = now;
    peers[0].state = PLAYING;
    CHECK(peers[0].s && odp_host(peers[0].s, &game, NULL, name, &peers[0].id) == ODP_OK);
    TELL("seed %u: %d peers for %u places%s\n", seed, count, (unsigned)game.max_players,
        bSlow ? ", slow connections" : "");
    for (int i = 1; i < count; ++i) if (rnd(3)) arrive(i);
    play(3000, 10);
    for (int actions = 8 + rnd(14); actions--; play(rnd(3000), 10)) act();

    /* Everybody is back. Whoever is dead is noticed within a minute. */
    for (int i = 0; i < count; ++i) if (is_away(&peers[i])) peers[i].back = now;
    play(12000, 10);
    play(65000, 50);
    size_t playing = 0;
    for (int i = 0; i < count; ++i) playing += peers[i].state == PLAYING;
    for (int i = 0; i < count; ++i)
    {
        if (peers[i].state != PLAYING) continue;
        for (int j = 0; j < count; ++j)
        {
            if (peers[j].state != PLAYING || lists(&peers[i], peers[j].id)) continue;
            fprintf(stderr, "seed %u: %d does not know %d\n", seed, i, j);
            abort();
        }
        CHECK(odp_players(peers[i].s, NULL, 0) == playing);
    }
    for (int i = count; i--;) if (peers[i].state) go(i, 0);
}

int main(int argc, char** argv)
{
    int runs = argc > 2 ? atoi(argv[2]) : argc > 1 ? 1 : 120;
    unsigned first = argc > 1 ? (unsigned)atoi(argv[1]) : 1;
    bTell = argc == 2;
    setvbuf(stdout, NULL, _IOLBF, 1024);
    (void)system_ms;
    (void)system_sleep;
    for (seed = first; seed < first + runs; ++seed) run();
    printf("%d random sessions ended in agreement. %d joins, %d timeouts, %d refusals, %d lost sessions.\n",
        runs, joins, timeouts, refusals, losses);
    return 0;
}
