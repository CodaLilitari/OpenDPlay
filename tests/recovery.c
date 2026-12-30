/* Players who disappear without a word, and those who arrive meanwhile.
 * Includes the source privately to end a peer the way a crash does. Runs over
 * loopback. No game resources are used. See LICENSE, LICENSE-ADDENDUM.md and
 * NOTICE. */
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#define _POSIX_C_SOURCE 200809L
#define now_ms system_ms
#include "../src/socket_compat.h"
#undef now_ms

/* Leaves out the moments when the test machine was busy with something else.
 * All peers share one thread, so nobody misses them. Wraps around early on. */
static uint32_t now_ms(void)
{
    static uint32_t last, elapsed = 0u - 2000;
    uint32_t t = system_ms();
    uint32_t step = last ? t - last : 0;
    last = t;
    return elapsed += step < 40 ? step : 40;
}

/* On one machine a connection is mostly there at once. Between two it takes a
 * moment. */
static int bSlowNetwork;
static int slow_poll(struct pollfd* p, int count, int ms)
{
    return bSlowNetwork ? 0 : socket_poll(p, count, ms);
}
#undef socket_poll
#define socket_poll slow_poll

#include "../src/opendplay.c"

#include <stdio.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test); abort(); \
} } while (0)

static const uint8_t app[16] = {
    0x5b,0x1e,0x5d,0x9c,0x4f,0x0a,0x2c,0x4e,0x8d,0x31,0x6a,0x27,0xb0,0xf4,0x93,0xc6
};
static const uint16_t password[] = {'k','e','y',0};

typedef struct sPeer
{
    odp_context* s;
    uint32_t id, joined, left; /* own ID, latest arrival and departure */
    int joins, leaves, packets;
} tPeer;

static tPeer host_game(const uint16_t* secret)
{
    static const uint16_t name[] = {'H','o','s','t',0};
    odp_session game = {.name = {'R','e','t','u','r','n',0}, .max_players = 6};
    tPeer host = {odp_create(), 0, 0, 0, 0, 0, 0};
    memcpy(game.application, app, sizeof(app));
    CHECK(host.s && odp_host(host.s, &game, secret, name, &host.id) == ODP_OK);
    return host;
}

static void service(tPeer* p)
{
    odp_event e;
    odp_event_kind kind;
    while ((kind = odp_poll(p->s, &e)) != ODP_IDLE)
    {
        CHECK(kind != ODP_SESSION_LOST);
        if (kind == ODP_PLAYER_JOINED) { p->joined = e.player; ++p->joins; }
        if (kind == ODP_PLAYER_LEFT) { p->left = e.player; ++p->leaves; }
        if (kind == ODP_DATA) ++p->packets;
    }
}

static void service_all(tPeer** peers, int count)
{
    for (int i = 0; i < count; ++i) service(peers[i]);
    sleep_ms(2);
}

/* Take the first free port, like a game which has just been started. */
static tPeer arrive(void)
{
    tPeer p = {odp_create(), 0, 0, 0, 0, 0, 0};
    CHECK(p.s && open_sockets(p.s, 0));
    return p;
}

static odp_session find(tPeer* p, tPeer** others, int count)
{
    odp_session found;
    uint32_t start = now_ms();
    int status;
    while (!(status = odp_find(p->s, "127.0.0.1", app, &found)))
    {
        service_all(others, count);
        CHECK(now_ms() - start < 4000);
    }
    CHECK(status == 1);
    return found;
}

static int begin(tPeer* p, const uint16_t* secret, tPeer** others, int count)
{
    static const uint16_t name[] = {'G','u','e','s','t',0};
    odp_session found = find(p, others, count);
    return odp_join_start(p->s, found.instance, secret, name);
}

/* Stops as soon as the host has given the newcomer's player an identifier. */
static tDpPlayer* almost(tPeer* p, tPeer** others, int count)
{
    for (odp_context* host = others[0]->s;;)
    {
        tDpPlayer* joining = host->joiningId ? lookup(host, host->joiningId) : NULL;
        if (joining && joining->reserved) return joining;
        CHECK(odp_join_poll(p->s, &p->id) == ODP_PENDING);
        service_all(others, count);
    }
}

static int finish(tPeer* p, tPeer** others, int count)
{
    int status;
    while ((status = odp_join_poll(p->s, &p->id)) == ODP_PENDING) service_all(others, count);
    return status;
}

/* One attempt, as a game makes it. Reports how long the join itself took. */
static int enter(tPeer* p, const uint16_t* secret, tPeer** others, int count, uint32_t* ms)
{
    int status = begin(p, secret, others, count);
    uint32_t start = now_ms();
    if (status == ODP_OK) status = finish(p, others, count);
    if (ms) *ms = now_ms() - start;
    return status;
}

/* The system closes the sockets of a process which crashes. Nobody is told. */
static void crash(tPeer* p)
{
    for (int i = 0; i < DP_STREAMS; ++i)
    {
        drop(&p->s->rx[i]);
        drop(&p->s->tx[i]);
    }
    if (p->s->listener != DP_INVALID_SOCKET) socket_close(p->s->listener);
    if (p->s->datagram != DP_INVALID_SOCKET) socket_close(p->s->datagram);
    if (p->s->discovery != DP_INVALID_SOCKET) socket_close(p->s->discovery);
    free(p->s);
    sockets_finish();
    p->s = NULL;
}

/* Its network fails. No new connection reaches it. If that lasts, those which
 * it has break as well. Do not service it until it is back. */
static void cut_off(tPeer* p)
{
    socket_close(p->s->listener);
    p->s->listener = DP_INVALID_SOCKET;
}

static void break_connections(tPeer* p)
{
    for (int i = 0; i < DP_STREAMS; ++i)
    {
        drop(&p->s->rx[i]);
        drop(&p->s->tx[i]);
    }
}

static void restore(tPeer* p)
{
    uint16_t port = p->s->local.tcp;
    p->s->listener = bind_port(SOCK_STREAM, port, port, NULL);
    CHECK(p->s->listener != DP_INVALID_SOCKET && listen(p->s->listener, DP_STREAMS) == 0);
}

/* What one peer knows about the machine of another. */
static tDpPlayer* machine_of(tPeer* p, uint32_t player)
{
    tDpPlayer* user = lookup(p->s, player);
    CHECK(player && user && lookup(p->s, user->owner));
    return lookup(p->s, user->owner);
}

/* Both directions, between two peers which must know each other. */
static void talk(tPeer* a, tPeer* b, tPeer** all, int count)
{
    int before[2] = {a->packets, b->packets};
    uint32_t start = now_ms();
    CHECK(odp_send(a->s, b->id, "hi", 2) == ODP_OK);
    CHECK(odp_send(b->s, a->id, "hi", 2) == ODP_OK);
    while (a->packets == before[0] || b->packets == before[1])
    {
        service_all(all, count);
        CHECK(now_ms() - start < 2000);
    }
}

static void settle(tPeer** all, int count, size_t players)
{
    uint32_t start = now_ms();
    for (;;)
    {
        int done = 1;
        service_all(all, count);
        for (int i = 0; i < count; ++i)
            if (odp_players(all[i]->s, NULL, 0) != players) done = 0;
        if (done) return;
        CHECK(now_ms() - start < 3000);
    }
}

/* A crashed player starts the game again on the same machine and port. */
static void test_restart(void)
{
    tPeer host = host_game(password), b = arrive(), a = arrive(), again;
    tPeer* all[] = {&host, &b, &again};
    uint32_t ms;
    CHECK(enter(&b, password, all, 1, NULL) == ODP_OK);
    tPeer* early[] = {&host, &b};
    CHECK(enter(&a, password, early, 2, NULL) == ODP_OK);
    tPeer* full[] = {&host, &b, &a};
    settle(full, 3, 3);
    uint32_t old = a.id;
    uint16_t port = a.s->local.tcp;
    crash(&a);

    /* While the previous owner of the address was heard a moment ago this may
     * be a second machine behind the same NAT. It must not remove a player. */
    again = arrive();
    CHECK(enter(&again, password, early, 2, NULL) == ODP_E_FULL);
    CHECK(again.s->local.tcp == port);
    odp_close(again.s);
    CHECK(!host.leaves && odp_players(host.s, NULL, 0) == 3);

    machine_of(&host, old)->seen -= DP_QUIET + 1;
    again = arrive();
    CHECK(enter(&again, password, early, 2, &ms) == ODP_OK);
    CHECK(again.s->local.tcp == port && again.id != old && ms < 1500);
    settle(all, 3, 3);
    CHECK(host.leaves == 1 && host.left == old && host.joined == again.id);
    CHECK(b.leaves == 1 && b.left == old && b.joined == again.id);
    talk(&again, &b, all, 3);
    talk(&again, &host, all, 3);
    odp_close(again.s);
    odp_close(b.s);
    odp_close(host.s);
}

/* The provider can pick another listener on restart. Keep two guests at
 * one IP with identical names. Both lose their streams, but one is still
 * listening while it loads. The old listener of the other refuses a return
 * connection. Neither an IP match nor a closed stream identifies a crash. */
static void test_changed_port(int version, int notify)
{
    tPeer host = host_game(NULL), busy = arrive(), cd = arrive(), again = arrive(), search = arrive();
    tPeer* all[] = {&host, &busy, &cd};
    odp_session game = host.s->session;
    game.max_players = 3;
    CHECK(odp_update(host.s, &game) == ODP_OK);
    CHECK(enter(&busy, NULL, all, 1, NULL) == ODP_OK);
    CHECK(enter(&cd, NULL, all, 2, NULL) == ODP_OK);
    settle(all, 3, 3);

    /* Exercise both host paths with real sockets and no CD dependency. */
    tDpPlayer* a = machine_of(&host, cd.id);
    tDpPlayer* b = machine_of(&host, busy.id);
    a->address.version = b->address.version = version;
    talk(&cd, &host, all, 3);
    talk(&busy, &host, all, 3);
    CHECK(a->address.ip == b->address.ip);
    CHECK(a->sourcePort && b->sourcePort);
    CHECK(again.s->local.tcp != a->address.tcp);
    uint32_t old = cd.id;
    break_connections(&busy);
    crash(&cd);
    service(&host);
    CHECK(!host.leaves);
    a->seen = b->seen = now_ms() - DP_QUIET - 1;
    if (version == DP_DIALECT)
    {
        // A temporary outage alone is not a request to replace the
        // player. Nor is an ordinary search from another OpenDPlay game.
        tDpAddress from = {a->address.ip, search.s->local.tcp, 0, DP_DIALECT};
        advertise(host.s, from);
        service(&host);
        CHECK(!host.leaves && a->listener == DP_UNCHECKED && b->listener == DP_UNCHECKED);
        // A CD query also leaves established players alone when
        // there is room, or when the query comes from another IP.
        from.version = DP_DX5;
        game.max_players = 4;
        CHECK(odp_update(host.s, &game) == ODP_OK);
        advertise(host.s, from);
        game.max_players = 3;
        CHECK(odp_update(host.s, &game) == ODP_OK);
        from.ip = htonl(0x7f000002);
        advertise(host.s, from);
        CHECK(a->listener == DP_UNCHECKED && b->listener == DP_UNCHECKED);
        from.ip = a->address.ip;
        advertise(host.s, from);
    }

    uint32_t start = now_ms();
    int notified = 0;
    while (!host.leaves)
    {
        service_all(all, 1);
        /* A departure on another stream may flush the return connection
         * before the host's next poll. The refusal must still count. */
        if (notify && !notified && a->listener == DP_CHECKED)
        {
            uint8_t goodbye[48] = {0};
            put32(goodbye + 32, 0x5021);
            control(host.s, a->address, DP_DELETE, goodbye, sizeof(goodbye));
            notified = 1;
        }
        CHECK(now_ms() - start < 5000); /* Windows retries a closed port. */
    }
    CHECK(host.leaves == 1 && host.left == old && lookup(host.s, busy.id));
    CHECK(enter(&again, NULL, all, 2, NULL) == ODP_OK);
    CHECK(again.s->session.num_players == 2 && again.id != old);
    all[2] = &again;
    settle(all, 3, 3);
    CHECK(busy.leaves == 1 && busy.left == old && !lookup(again.s, old));
    talk(&busy, &again, all, 3);
    talk(&busy, &host, all, 3);
    CHECK(host.leaves == 1);
    odp_close(search.s);
    odp_close(again.s);
    odp_close(busy.s);
    odp_close(host.s);
}

/* One guest is loading a level and polls nothing for a while. */
static void test_busy_guest(void)
{
    tPeer host = host_game(NULL), busy = arrive(), b = arrive(), c = arrive();
    tPeer* early[] = {&host};
    uint32_t second, start;
    int status;
    CHECK(enter(&busy, NULL, early, 1, NULL) == ODP_OK);
    /* It costs the first newcomer a moment. Nobody waits for it again. Not
     * even one who came at the same time. */
    find(&c, early, 1);
    CHECK(begin(&b, NULL, early, 1) == ODP_OK);
    while (!host.s->joiningId)
    {
        CHECK(odp_join_poll(b.s, &b.id) == ODP_PENDING);
        service_all(early, 1);
    }
    CHECK(begin(&c, NULL, early, 1) == ODP_OK);
    start = now_ms();
    while ((status = odp_join_poll(b.s, &b.id)) == ODP_PENDING)
    {
        CHECK(odp_join_poll(c.s, &c.id) == ODP_PENDING);
        /* The worst case: it talks, but its acknowledgement is stuck. */
        machine_of(&host, busy.id)->seen = now_ms();
        service_all(early, 1);
    }
    CHECK(status == ODP_OK && now_ms() - start >= DP_QUIET - 100 && now_ms() - start < 3000);
    tPeer* more[] = {&host, &b};
    CHECK(finish(&c, more, 2) == ODP_OK && now_ms() - start < 3500);
    CHECK(!busy.joins && machine_of(&host, busy.id)->bSilent);
    tPeer* all[] = {&host, &b, &c, &busy};
    settle(all, 4, 4);
    CHECK(busy.joins == 2 && !busy.leaves && !host.leaves);
    talk(&busy, &b, all, 4);
    talk(&busy, &c, all, 4);
    CHECK(!machine_of(&host, busy.id)->bSilent);

    /* It polls again, so the next introduction is acknowledged as usual. */
    odp_close(c.s);
    tPeer* three[] = {&host, &b, &busy};
    settle(three, 3, 3);
    c = arrive();
    CHECK(enter(&c, NULL, three, 3, &second) == ODP_OK && second < 1500);
    settle(all, 4, 4);

    /* Nor long for one who fell silent some time ago. */
    odp_close(c.s);
    settle(three, 3, 3);
    machine_of(&host, busy.id)->seen -= DP_QUIET;
    c = arrive();
    uint32_t third;
    CHECK(enter(&c, NULL, more, 2, &third) == ODP_OK);
    CHECK(third >= DP_QUIET / 4 && third < DP_QUIET / 2);
    CHECK(machine_of(&host, busy.id)->bSilent);
    settle(all, 4, 4);

    /* Leaving ends the wait for it. */
    tPeer d = arrive();
    tPeer* others[] = {&host, &b, &c};
    CHECK(begin(&d, NULL, others, 3) == ODP_OK);
    start = now_ms();
    while ((status = odp_join_poll(d.s, &d.id)) == ODP_PENDING)
    {
        service_all(others, 3);
        if (busy.s && now_ms() - start > 300)
        {
            CHECK(!d.s->hostId); /* still waiting */
            int before = host.leaves;
            odp_close(busy.s);
            busy.s = NULL;
            while (host.leaves == before) service_all(others, 3);
            for (int i = 0; i < DP_RECORDS; ++i) CHECK(!host.s->players[i].waiting);
        }
    }
    CHECK(status == ODP_OK && now_ms() - start < 1500);
    odp_close(d.s);
    odp_close(c.s);
    odp_close(b.s);
    odp_close(host.s);
}

/* One guest is gone for good. */
static void test_lost_guest(void)
{
    tPeer host = host_game(NULL), lost = arrive(), b = arrive();
    tPeer* early[] = {&host};
    uint32_t ms;
    CHECK(enter(&lost, NULL, early, 1, NULL) == ODP_OK);
    tPeer* pair[] = {&host, &lost};
    settle(pair, 2, 2);
    uint32_t gone = lost.id;
    crash(&lost);
    CHECK(enter(&b, NULL, early, 1, &ms) == ODP_OK && ms < 4000);
    tPeer* all[] = {&host, &b};
    settle(all, 2, 3);
    talk(&b, &host, all, 2);

    /* The host gives up on it after a minute and tells everybody. */
    machine_of(&host, gone)->seen -= 60001;
    settle(all, 2, 2);
    CHECK(host.leaves == 1 && host.left == gone);
    CHECK(b.leaves == 1 && b.left == gone);
    for (int i = 0; i < DP_RECORDS; ++i) CHECK(!host.s->players[i].unaware);
    odp_close(b.s);
    odp_close(host.s);
}

/* A newcomer crashes after the others were told about its machine. Its next
 * attempt has another ID and the same address. */
static void test_unfinished_join(void)
{
    tPeer host = host_game(NULL), b = arrive(), c = arrive();
    tPeer* early[] = {&host};
    tPeer* pair[] = {&host, &b};
    uint32_t start, ms;
    CHECK(enter(&b, NULL, early, 1, NULL) == ODP_OK);
    settle(pair, 2, 2);
    CHECK(begin(&c, NULL, pair, 2) == ODP_OK);
    tDpAddress address = {htonl(0x7f000001), c.s->local.tcp, 0, 0};
    start = now_ms();
    while (!machine(b.s, address))
    {
        CHECK(!c.s->hostId && odp_join_poll(c.s, &c.id) == ODP_PENDING);
        service_all(pair, 2);
        CHECK(now_ms() - start < 6000);
    }
    uint32_t stale = machine(b.s, address)->owner;
    crash(&c);
    c = arrive();
    CHECK(enter(&c, NULL, pair, 2, &ms) == ODP_OK && ms < 1500);
    CHECK(c.s->local.tcp == address.tcp && c.s->systemId != stale);
    tPeer* all[] = {&host, &b, &c};
    settle(all, 3, 3);
    CHECK(!lookup(b.s, stale) && !lookup(host.s, stale));
    talk(&b, &c, all, 3);
    odp_close(c.s);
    odp_close(b.s);
    odp_close(host.s);
}

/* One who gives up in the middle of a join, or falls silent, lets others in. */
static void test_abandoned_join(void)
{
    for (int silent = 0; silent < 2; ++silent)
    {
        tPeer host = host_game(NULL), a = arrive(), b = arrive();
        tPeer* early[] = {&host};
        tPeer* pair[] = {&host, &b};
        uint32_t ms;
        find(&b, early, 1);
        CHECK(begin(&a, NULL, early, 1) == ODP_OK);
        while (!host.s->joiningId)
        {
            CHECK(odp_join_poll(a.s, &a.id) == ODP_PENDING);
            service_all(early, 1);
        }
        /* There is no hurry as long as nobody else asks. */
        lookup(host.s, host.s->joiningId)->seen -= DP_QUIET + 1;
        service(&host);
        CHECK(host.s->joiningId);
        lookup(host.s, host.s->joiningId)->seen += DP_QUIET;
        if (!silent) crash(&a);
        CHECK(enter(&b, NULL, early, 1, &ms) == ODP_OK);
        CHECK(ms < (silent ? DP_QUIET + 1000u : 1000u));
        settle(pair, 2, 2);
        if (silent)
        {
            /* It wakes up too late and is told so. */
            CHECK(finish(&a, pair, 2) < 0);
            odp_close(a.s);
        }
        talk(&host, &b, pair, 2);
        CHECK(!host.leaves && odp_players(host.s, NULL, 0) == 2);
        odp_close(b.s);
        odp_close(host.s);
    }
}

/* The CD provider can close the stream as soon as it asks for a system
 * player ID. The answer travels back over a separate connection. */
static void test_cd_queue(void)
{
    tPeer host = host_game(NULL), a = arrive(), b = arrive();
    tPeer* early[] = {&host};
    find(&b, early, 1);
    CHECK(begin(&a, NULL, early, 1) == ODP_OK);
    almost(&a, early, 1); /* block a second admission until we finish */

    tDpStream request = {.fd = DP_INVALID_SOCKET};
    CHECK(open_stream(&request, b.s->host));
    request.used = 32;
    header(b.s, request.data, DP_REQUEST_ID, request.used);
    put16(request.data + 26, DP_DX5);
    put32(request.data + 28, 9);
    for (uint32_t start = now_ms(); request.used; sleep_ms(2))
        CHECK(flush(&request) && now_ms() - start < 1000);
    drop(&request);
    for (uint32_t start = now_ms(); !host.s->bQueue;)
    {
        service_all(early, 1);
        CHECK(now_ms() - start < 1000);
    }
    for (int i = 0; i < 5; ++i) service_all(early, 1);
    CHECK(host.s->bQueue);
    CHECK(finish(&a, early, 1) == ODP_OK);
    for (uint32_t start = now_ms(); !host.joins || !host.s->joiningId;)
    {
        service_all(early, 1);
        CHECK(now_ms() - start < 1000);
    }
    tDpPlayer* next = lookup(host.s, host.s->joiningId);
    CHECK(next && next->address.version == DP_DX5 && next->address.tcp == b.s->local.tcp);
    odp_close(b.s);
    odp_close(a.s);
    odp_close(host.s);
}


/* From the identifier of its player on, a guest takes itself for joined. */
static void test_slow_join(void)
{
    tPeer host = host_game(NULL), a = arrive(), b = arrive();
    tPeer* early[] = {&host};
    tPeer* all[] = {&host, &a, &b};
    find(&b, early, 1);
    CHECK(begin(&a, NULL, early, 1) == ODP_OK);
    tDpPlayer* slow = almost(&a, early, 1);
    CHECK(begin(&b, NULL, early, 1) == ODP_OK);
    for (uint32_t start = now_ms(); now_ms() - start < 60;)
    {
        CHECK(odp_join_poll(b.s, &b.id) == ODP_PENDING);
        service_all(early, 1);
    }
    CHECK(host.s->bQueue);
    slow->seen -= DP_QUIET + 1000;
    service(&host);
    CHECK(host.s->joiningId && slow->reserved);
    CHECK(finish(&a, early, 1) == ODP_OK && finish(&b, all, 2) == ODP_OK);
    settle(all, 3, 3);
    talk(&a, &b, all, 3);
    odp_close(b.s);
    odp_close(a.s);
    odp_close(host.s);
}

/* The game loads its level as soon as it has joined, and does not poll until
 * that is done. The other guests should have heard of it by then. */
static void test_introductions(void)
{
    tPeer host = host_game(NULL), a = arrive(), b = arrive(), c = arrive(), d = arrive();
    tPeer* all[] = {&host, &a, &b, &c, &d};
    CHECK(enter(&a, NULL, all, 1, NULL) == ODP_OK);
    CHECK(begin(&b, NULL, all, 2) == ODP_OK);
    almost(&b, all, 2);
    bSlowNetwork = 1;
    uint32_t start = now_ms();
    int status, bTwice = 0;
    while ((status = odp_join_poll(b.s, &b.id)) == ODP_PENDING)
    {
        /* Meanwhile an answer which comes twice does no harm. */
        if (b.s->bJoined && !bTwice++)
            reply_id(host.s, lookup(host.s, b.s->systemId)->address, 8);
        service_all(all, 2);
        if (now_ms() - start > 100) bSlowNetwork = 0;
    }
    CHECK(status == ODP_OK && bTwice && !bSlowNetwork);
    CHECK(odp_join_poll(b.s, &b.id) == ODP_E_STATE);
    start = now_ms();
    while (a.joined != b.id)
    {
        service_all(all, 2);
        CHECK(now_ms() - start < 500);
    }

    /* A machine which is gone does not hold it up for long. */
    CHECK(begin(&c, NULL, all, 3) == ODP_OK);
    almost(&c, all, 3);
    bSlowNetwork = 1;
    start = now_ms();
    CHECK(finish(&c, all, 3) == ODP_OK);
    CHECK(now_ms() - start >= DP_QUIET / 4 && now_ms() - start < DP_QUIET / 2);
    bSlowNetwork = 0;
    settle(all, 4, 4);

    /* Whoever has joined is no longer late, whatever happens meanwhile. */
    CHECK(begin(&d, NULL, all, 4) == ODP_OK);
    almost(&d, all, 4);
    bSlowNetwork = 1;
    while (!d.s->bJoined)
    {
        CHECK(odp_join_poll(d.s, &d.id) == ODP_PENDING);
        service_all(all, 4);
    }
    d.s->joinTime -= 6000;
    CHECK(odp_join_poll(d.s, &d.id) == ODP_OK);
    bSlowNetwork = 0;
    settle(all, 5, 5);
    for (int i = 5; i-- > 0;) odp_close(all[i]->s);
}

/* A Microsoft host does not notice that a returning player has the address of
 * one who crashed. It asks the dead one to acknowledge the newcomer, and it
 * lists both. */
static void test_predecessor(void)
{
    enum { GHOST = 0x5001 };
    tPeer host = host_game(NULL), busy = arrive(), a = arrive();
    tPeer* early[] = {&host};
    tPeer* all[] = {&host, &a, &busy};
    CHECK(enter(&busy, NULL, early, 1, NULL) == ODP_OK);
    CHECK(begin(&a, NULL, early, 1) == ODP_OK);
    tDpPlayer* joining = NULL;
    while (!joining || !joining->address.udp)
    {
        CHECK(odp_join_poll(a.s, &a.id) == ODP_PENDING);
        service_all(early, 1);
        joining = host.s->joiningId ? lookup(host.s, host.s->joiningId) : NULL;
    }
    CHECK(joining->waiting && !a.s->hostId); /* for the busy one */
    for (uint32_t id = GHOST; id < GHOST + 2; ++id)
    {
        tDpPlayer* ghost = lookup(host.s, 0);
        ghost->player.id = id;
        ghost->owner = GHOST;
        ghost->address = joining->address;
        ghost->seen = ghost->ping = now_ms();
        /* The guest who stayed connected knew the old player. The host's
         * introduction of its replacement is waiting on that guest's stream. */
        tDpPlayer* known = lookup(busy.s, 0);
        CHECK(known);
        *known = *ghost;
    }
    uint64_t bit = UINT64_C(1) << (joining - host.s->players);
    joining->waiting |= bit;
    CHECK(announce(host.s, joining->address, DP_FORWARD, joining));
    for (uint32_t start = now_ms(); joining->waiting & bit;)
    {
        CHECK(odp_join_poll(a.s, &a.id) == ODP_PENDING);
        service_all(early, 1);
        CHECK(now_ms() - start < 1000);
    }
    CHECK(!a.s->hostId && finish(&a, early, 1) == ODP_OK);
    CHECK(odp_players(a.s, NULL, 0) == 3 && !lookup(a.s, GHOST) && !lookup(a.s, GHOST + 1));
    CHECK(odp_is_previous_player(a.s, GHOST + 1));
    CHECK(!odp_is_previous_player(a.s, GHOST) && !odp_is_previous_player(a.s, 0));
    CHECK(!odp_is_previous_player(a.s, busy.id) && !odp_is_previous_player(a.s, a.id));
    CHECK(!odp_is_previous_player(a.s, GHOST + 2) && !odp_is_previous_player(busy.s, GHOST + 1));
    tDpPlayer* returned = lookup(a.s, 0);
    CHECK(returned);
    returned->player.id = GHOST + 1;
    returned->owner = busy.s->systemId;
    CHECK(!odp_is_previous_player(a.s, GHOST + 1)); /* ID back in use */
    memset(returned, 0, sizeof(*returned));
    remove_player(host.s, GHOST);
    settle(all, 3, 3);
    CHECK(busy.leaves == 1 && busy.left == GHOST + 1 && busy.joined == a.id);
    CHECK(odp_is_previous_player(busy.s, GHOST + 1));
    CHECK(!odp_is_previous_player(busy.s, GHOST) && !odp_is_previous_player(busy.s, a.id));
    CHECK(!odp_is_previous_player(busy.s, busy.id) && !odp_is_previous_player(busy.s, host.id));
    talk(&a, &busy, all, 3);

    /* A long match may see more replacements than there are seats. */
    for (int i = 0; i < ODP_MAX_PLAYERS; ++i)
        remember_previous(busy.s, GHOST + 2 + i);
    CHECK(!odp_is_previous_player(busy.s, GHOST + 1));
    CHECK(odp_is_previous_player(busy.s, GHOST + 2));
    CHECK(odp_is_previous_player(busy.s, GHOST + 1 + ODP_MAX_PLAYERS));
    odp_close(a.s);
    odp_close(busy.s);
    odp_close(host.s);
}

/* The host tells those who take part without belonging to the game. */
static void test_dismissal(void)
{
    tPeer host = host_game(NULL), b = arrive(), c = arrive(), d = arrive();
    tPeer* pair[] = {&host, &b};
    tPeer* three[] = {&host, &b, &c};
    uint8_t packet[DP_HEADER] = {0};
    odp_event e;
    odp_event_kind kind;
    CHECK(enter(&b, NULL, pair, 1, NULL) == ODP_OK);
    CHECK(enter(&c, NULL, pair, 2, NULL) == ODP_OK);
    settle(three, 3, 3);

    /* Nobody else may say so. Someone who only searches does not care. */
    find(&d, three, 3);
    CHECK(control(b.s, machine_of(&b, c.id)->address, DP_DEAD, packet, sizeof(packet)));
    tDpAddress searching = {htonl(0x7f000001), d.s->local.tcp, 0, DP_DIALECT};
    dismiss(host.s, searching);
    for (uint32_t start = now_ms(); now_ms() - start < 60;)
    {
        odp_session found;
        CHECK(odp_find(d.s, "127.0.0.1", app, &found) == 1);
        service_all(three, 3);
    }
    odp_close(d.s);

    /* The host gave up on one which was cut off. It is back and still pings. */
    expel(host.s, b.s->systemId);
    machine_of(&b, host.id)->ping -= 5001;
    uint32_t start = now_ms();
    while ((kind = odp_poll(b.s, &e)) != ODP_SESSION_LOST)
    {
        if (kind == ODP_IDLE) { service(&host); service(&c); sleep_ms(2); }
        CHECK(now_ms() - start < 1000);
    }
    odp_close(b.s);
    CHECK(odp_players(host.s, NULL, 0) == 2);

    /* It also gave up on one which joined too slowly. */
    tPeer* rest[] = {&host, &c};
    d = arrive();
    CHECK(begin(&d, NULL, rest, 2) == ODP_OK);
    expel(host.s, almost(&d, rest, 2)->owner);
    start = now_ms();
    int status;
    while ((status = odp_join_poll(d.s, &d.id)) == ODP_PENDING) service_all(rest, 2);
    while (status == ODP_OK && odp_poll(d.s, &e) != ODP_SESSION_LOST) service_all(rest, 2);
    CHECK(now_ms() - start < 1000);
    odp_close(d.s);
    settle(rest, 2, 2);
    odp_close(c.s);
    odp_close(host.s);
}

/* A guest asks for its identifiers again because the host is busy. */
static void test_repeated_requests(void)
{
    tPeer host = host_game(NULL), a = arrive();
    tPeer* early[] = {&host};
    tPeer* pair[] = {&host, &a};
    CHECK(begin(&a, NULL, early, 1) == ODP_OK);
    request_id(a.s, 9);
    while (!a.s->systemId)
    {
        CHECK(odp_join_poll(a.s, &a.id) == ODP_PENDING);
        service_all(early, 1);
    }
    /* [MC-DPL4CS] 3.1.5: ignore an answer without a request. */
    uint8_t answer[68] = {0};
    receive_id(a.s, answer, sizeof(answer));
    put32(answer + 28, 0x4321);
    receive_id(a.s, answer, sizeof(answer));
    put32(answer + 64, DP_FULL);
    receive_id(a.s, answer, sizeof(answer));
    while (!a.s->hostId)
    {
        CHECK(odp_join_poll(a.s, &a.id) == ODP_PENDING);
        service_all(early, 1);
    }
    CHECK(finish(&a, early, 1) == ODP_OK);
    settle(pair, 2, 2);
    talk(&host, &a, pair, 2);
    odp_close(a.s);
    odp_close(host.s);
}

/* Microsoft's host counts a machine in as soon as it has the roster. It admits
 * the next one before the first has made its player. Do the same here. */
static void test_simultaneous_joins(void)
{
    enum { NUM = 4 };
    tPeer host = host_game(NULL), guests[NUM];
    tPeer* all[NUM + 1] = {&host};
    int status[NUM];
    size_t listed[NUM];
    uint32_t start, slowest = 0;
    for (int i = 0; i < NUM; ++i)
    {
        guests[i] = arrive();
        all[i + 1] = &guests[i];
        CHECK(begin(&guests[i], NULL, all, 1) == ODP_OK);
        status[i] = ODP_PENDING;
    }
    start = now_ms();
    for (int left = NUM; left;)
    {
        const tDpPlayer* admitted = host.s->joiningId ? lookup(host.s, host.s->joiningId) : NULL;
        if (admitted && admitted->address.udp && !admitted->bRoster) host.s->joiningId = 0;
        service_all(all, 1);
        for (int i = 0; i < NUM; ++i)
        {
            if (status[i] == ODP_OK) { service(&guests[i]); continue; }
            status[i] = odp_join_poll(guests[i].s, &guests[i].id);
            CHECK(status[i] >= 0);
            if (status[i] != ODP_OK) continue;
            listed[i] = odp_players(guests[i].s, NULL, 0);
            slowest = now_ms() - start;
            --left;
        }
        for (int i = 0; i < DP_RECORDS; ++i) CHECK(!host.s->players[i].bSilent);
    }
    CHECK(slowest < DP_QUIET / 2);
    settle(all, NUM + 1, NUM + 1);
    for (int i = 0; i < NUM; ++i)
    {
        /* Each guest has every other player once, from the roster or later. */
        odp_player list[ODP_MAX_PLAYERS];
        size_t count = odp_players(guests[i].s, list, ODP_MAX_PLAYERS);
        for (size_t j = 0; j < count; ++j)
            for (size_t k = 0; k < j; ++k) CHECK(list[j].id != list[k].id);
        CHECK(!guests[i].leaves && listed[i] + guests[i].joins == NUM + 1);
        for (int j = 0; j < i; ++j) talk(&guests[i], &guests[j], all, NUM + 1);
    }
    for (int i = 0; i < NUM; ++i) odp_close(guests[i].s);
    odp_close(host.s);
}

/* A guest's streams are independent. One from another player can be ahead of
 * the host's, and need not come from the host's address. */
static void test_early_visitor(void)
{
    tPeer host = host_game(NULL), b = arrive(), leaver = arrive(), c = arrive();
    tPeer* pair[] = {&host, &b};
    tPeer* three[] = {&host, &b, &leaver};
    CHECK(enter(&b, NULL, pair, 1, NULL) == ODP_OK);
    CHECK(enter(&leaver, NULL, pair, 2, NULL) == ODP_OK);
    settle(three, 3, 3);

    /* Without a join under way only the host is welcome. */
    find(&c, three, 3);
    uint32_t ip = c.s->host.ip, start;
    int open[2] = {0, 0};
    for (int joining = 0; joining < 2; ++joining)
    {
        tDpStream visitor = {.fd = DP_INVALID_SOCKET};
        tDpAddress to = {ip, c.s->local.tcp, 0, 0};
        c.s->host.ip = htonl(0x0a000001);
        c.s->bJoining = joining;
        CHECK(open_stream(&visitor, to));
        for (start = now_ms(); now_ms() - start < 100 && !open[joining]; sleep_ms(2))
        {
            accept_streams(c.s);
            for (int i = 0; i < DP_STREAMS; ++i)
                if (c.s->rx[i].fd != DP_INVALID_SOCKET && !c.s->rx[i].address.tcp) open[joining] = 1;
        }
        drop(&visitor);
        c.s->bJoining = 0;
        c.s->host.ip = ip;
    }
    CHECK(!open[0] && open[1]);

    /* The host has introduced the newcomer. When it sends the roster it has
     * neither heard of b's player nor that another one is leaving. */
    CHECK(begin(&c, NULL, three, 3) == ODP_OK);
    start = now_ms();
    tDpPlayer* user = lookup(host.s, b.id);
    uint16_t udp = user->address.udp;
    user->address.udp = 0;
    while (!c.s->systemId)
    {
        CHECK(odp_join_poll(c.s, &c.id) == ODP_PENDING);
        if (!c.s->systemId) service_all(three, 3);
        CHECK(now_ms() - start < 4000);
    }
    tDpAddress to = {ip, c.s->local.tcp, c.s->local.udp, DP_DIALECT};
    uint8_t packet[48] = {0};
    CHECK(announce(b.s, to, DP_CREATE, lookup(b.s, b.id)));
    put32(packet + 32, leaver.s->systemId);
    CHECK(control(leaver.s, to, DP_DELETE, packet, sizeof(packet)));
    for (uint32_t early = now_ms(); now_ms() - early < 100; sleep_ms(2))
    {
        service(&b);
        service(&leaver);
        CHECK(odp_join_poll(c.s, &c.id) == ODP_PENDING);
    }
    CHECK(!c.s->hostId);
    CHECK(finish(&c, three, 3) == ODP_OK);
    CHECK(lookup(c.s, b.id) && !lookup(c.s, leaver.id) && lookup(host.s, leaver.id));
    user->address.udp = udp;
    odp_close(leaver.s);
    tPeer* all[] = {&host, &b, &c};
    settle(all, 3, 3);
    CHECK(!c.joins && !c.leaves); /* odp_players told all that */
    talk(&b, &c, all, 3);
    odp_close(c.s);
    odp_close(b.s);
    odp_close(host.s);
}

/* Others leave while a guest is between the roster and its own player. */
static void test_departure_during_join(void)
{
    tPeer host = host_game(NULL), b = arrive(), polite = arrive(), hasty = arrive(), c = arrive();
    tPeer* all[] = {&host, &b, &polite, &hasty};
    uint32_t start = now_ms();
    CHECK(enter(&b, NULL, all, 1, NULL) == ODP_OK);
    CHECK(enter(&polite, NULL, all, 2, NULL) == ODP_OK);
    CHECK(enter(&hasty, NULL, all, 3, NULL) == ODP_OK);
    settle(all, 4, 4);
    CHECK(begin(&c, NULL, all, 4) == ODP_OK);
    while (!c.s->hostId)
    {
        CHECK(odp_join_poll(c.s, &c.id) == ODP_PENDING);
        if (!c.s->hostId) service_all(all, 4);
        CHECK(now_ms() - start < 6000);
    }
    CHECK(lookup(c.s, polite.id) && lookup(c.s, hasty.id));
    odp_close(polite.s);
    /* This one only gets to tell the host, which passes it on. */
    uint8_t packet[48] = {0};
    put32(packet + 32, hasty.id);
    CHECK(control(hasty.s, hasty.s->host, DP_DELETE, packet, sizeof(packet)));
    put32(packet + 32, hasty.s->systemId);
    CHECK(control(hasty.s, hasty.s->host, DP_DELETE, packet, sizeof(packet)));
    crash(&hasty);
    CHECK(finish(&c, all, 2) == ODP_OK);
    tPeer* rest[] = {&host, &b, &c};
    settle(rest, 3, 3);
    CHECK(b.leaves == 2 && host.leaves == 2);
    CHECK(!lookup(c.s, polite.id) && !lookup(c.s, hasty.id));
    talk(&b, &c, rest, 3);
    odp_close(c.s);

    /* The host itself leaves. That ends the join. */
    c = arrive();
    CHECK(begin(&c, NULL, all, 2) == ODP_OK);
    while (!c.s->hostId)
    {
        CHECK(odp_join_poll(c.s, &c.id) == ODP_PENDING);
        if (!c.s->hostId) service_all(all, 2);
    }
    start = now_ms();
    odp_close(host.s);
    int status;
    while ((status = odp_join_poll(c.s, &c.id)) == ODP_PENDING) sleep_ms(2);
    CHECK(status == ODP_E_TIMEOUT && now_ms() - start < 1000);
    odp_close(c.s);
    b.s->systemId = 0; /* nobody is left to say goodbye to */
    odp_close(b.s);
}

/* Somebody joins while one guest cannot be reached. The host's introduction
 * and the newcomer's own are lost with their connections. */
static void test_cut_off_guest(int late)
{
    tPeer host = host_game(NULL), b = arrive(), c = arrive();
    tPeer* early[] = {&host};
    tPeer* all[] = {&host, &c, &b};
    uint32_t start;
    CHECK(enter(&b, NULL, early, 1, NULL) == ODP_OK);
    tPeer* pair[] = {&host, &b};
    settle(pair, 2, 2);
    cut_off(&b);
    if (!late) break_connections(&b);
    CHECK(enter(&c, NULL, early, 1, NULL) == ODP_OK);
    settle(all, 2, 3);
    /* The host's introduction can have left it already and still get lost. */
    if (late) break_connections(&b);
    start = now_ms();
    while (machine_of(&host, b.id)->repeat != 1 || machine_of(&c, b.id)->repeat != 1)
    {
        service_all(all, 2);
        CHECK(now_ms() - start < 5000); /* Windows tries a closed port for a while */
    }
    /* Nobody keeps calling it in the meantime. */
    for (start = now_ms(); now_ms() - start < 100;)
    {
        service_all(all, 2);
        CHECK(machine_of(&host, b.id)->repeat == 1 && machine_of(&c, b.id)->repeat == 1);
    }
    restore(&b);
    start = now_ms();
    while (!lookup(b.s, c.id))
    {
        service_all(all, 3);
        /* Games talk all the time. Otherwise the next ping would do. */
        for (int i = 0; i < 3; ++i) CHECK(odp_send(all[i]->s, ODP_ALL_PLAYERS, "x", 1) == ODP_OK);
        CHECK(now_ms() - start < 3000);
    }
    settle(all, 3, 3);
    talk(&b, &c, all, 3);
    CHECK(b.joins == 1 && !c.joins && !b.leaves && !c.leaves && !host.leaves);
    /* Everybody has acknowledged everybody. */
    for (int i = 0; i < DP_RECORDS; ++i) CHECK(!host.s->players[i].unaware);
    /* One repetition per second is enough for a stream which keeps breaking. */
    tDpPlayer* peer = machine_of(&c, b.id);
    peer->repeat = 2;
    peer->repeated = now_ms();
    service(&c);
    CHECK(peer->repeat == 2);
    odp_close(c.s);
    odp_close(b.s);
    odp_close(host.s);
}

/* The listing says that a game is full. It may still have one's own place. */
static void test_full_game(void)
{
    tPeer host = host_game(NULL), a = arrive();
    tPeer* early[] = {&host};
    tPeer* pair[] = {&host, &a};
    odp_session game = host.s->session;
    game.max_players = 2;
    game.flags = 0;
    CHECK(odp_update(host.s, &game) == ODP_OK);
    CHECK(enter(&a, NULL, early, 1, NULL) == ODP_OK);
    settle(pair, 2, 2);
    uint32_t old = a.id;
    uint16_t port = a.s->local.tcp;
    crash(&a);
    a = arrive();
    CHECK(enter(&a, NULL, early, 1, NULL) == ODP_E_FULL); /* too soon to tell */
    CHECK(a.s->local.tcp == port && a.s->session.num_players == 2);
    odp_close(a.s);
    machine_of(&host, old)->seen -= DP_QUIET + 1;
    a = arrive();
    tPeer stranger = arrive();
    CHECK(a.s->local.tcp == port && stranger.s->local.tcp != port);
    CHECK(enter(&stranger, NULL, early, 1, NULL) == ODP_E_FULL);
    CHECK(stranger.s->session.num_players == 2);
    odp_close(stranger.s);
    CHECK(enter(&a, NULL, early, 1, NULL) == ODP_OK);
    CHECK(a.s->session.num_players == 1);
    settle(pair, 2, 2);
    CHECK(host.left == old);

    /* It was full at the last look, but somebody has just left. */
    stranger = arrive();
    odp_session found = find(&stranger, pair, 2);
    CHECK(found.num_players == 2);
    odp_close(a.s);
    settle(early, 1, 1);
    CHECK(odp_join_start(stranger.s, found.instance, NULL, password) == ODP_OK);
    CHECK(finish(&stranger, early, 1) == ODP_OK);
    a = stranger;
    settle(pair, 2, 2);

    /* The host makes room for another one. The guest was told of two. */
    game.max_players = 3;
    CHECK(odp_update(host.s, &game) == ODP_OK);
    tPeer b = arrive();
    tPeer* all[] = {&host, &a, &b};
    CHECK(enter(&b, NULL, pair, 2, NULL) == ODP_OK);
    settle(all, 3, 3);
    talk(&a, &b, all, 3);
    odp_close(b.s);
    odp_close(a.s);
    odp_close(host.s);
}

/* Windows reports datagrams to a player who has crashed as errors, one each. */
static void test_closed_port(void)
{
    tPeer host = host_game(NULL), a = arrive(), b = arrive();
    tPeer* all[] = {&host, &a, &b};
    CHECK(enter(&a, NULL, all, 1, NULL) == ODP_OK);
    CHECK(enter(&b, NULL, all, 2, NULL) == ODP_OK);
    settle(all, 3, 3);
    crash(&a);
    for (int round = 0; round < 5; ++round)
    {
        int before = host.packets;
        static const uint8_t huge[6000];
        tDpAddress to = {htonl(0x7f000001), 0, host.s->local.udp, 0};
        for (int i = 0; i < 20; ++i) odp_send(host.s, ODP_ALL_PLAYERS, "to all", 6);
        CHECK(send_datagram(b.s, to, huge, sizeof(huge)) == ODP_OK);
        for (int i = 0; i < 5; ++i) CHECK(odp_send(b.s, host.id, "from b", 6) == ODP_OK);
        for (uint32_t start = now_ms(); now_ms() - start < 60;) sleep_ms(2);
        service(&host); /* one frame of the game */
        CHECK(host.packets - before == 5);
        service(&b);
    }
    odp_close(b.s);
    odp_close(host.s);
}

/* [MC-DPL4CS] 2.2.29. Jedi Knight adds the password once it has been typed. */
static void test_password_search(void)
{
    tPeer host = host_game(password);
    tPeer c = arrive();
    tDpAddress to = {htonl(0x7f000001), 0, DP_PORT, 0};
    uint8_t data[62] = {0};
    header(c.s, data, DP_ENUM, sizeof(data));
    memcpy(data + 28, app, sizeof(app));
    put32(data + 44, 32); /* from the signature at byte 20 */
    put32(data + 48, 0x42);
    memcpy(data + 52, "j\0e\0d\0i\0", 8);
    memcpy(c.s->session.application, app, sizeof(app));
    c.s->host = to;
    c.s->bQuery = 1;
    CHECK(send_datagram(c.s, to, data, sizeof(data)) == ODP_OK);
    uint32_t start = now_ms();
    while (!c.s->bFound)
    {
        service(&host);
        pump(c.s);
        sleep_ms(2);
        CHECK(now_ms() - start < 2000);
    }
    CHECK(c.s->session.flags & ODP_PASSWORD_REQUIRED);
    odp_close(c.s);
    odp_close(host.s);
}

/* An ADDFORWARD for a system player, as a v14 host sends it. Its owner and a
 * CREATEPLAYER command turn it into another player of that machine. */
static void introduction(uint8_t data[128], uint32_t id, tDpAddress address)
{
    memset(data, 0, 128);
    put16(data + 24, DP_FORWARD);
    put32(data + 32, id);
    put32(data + 40, 28);
    put32(data + 48, 80);
    put32(data + 52, 5);
    put32(data + 56, id);
    put32(data + 68, 32);
    put32(data + 80, id);
    put32(data + 84, 48);
    put32(data + 88, DP_DIALECT);
    write_provider(data + 96, address);
}

/* A player on the host's machine may use 127.0.0.1. Others must not. */
static void test_local_address(void)
{
    static const uint8_t none[4] = {0};
    tDpAddress local = {htonl(0x7f000001), 2301, 2351, DP_DIALECT};
    tDpAddress lan = {htonl(0xc0a8010a), 2300, 2350, DP_DIALECT};
    uint8_t p[32];
    write_provider(p, local);
    CHECK(!memcmp(p + 4, none, 4) && !memcmp(p + 20, none, 4));
    CHECK(ntohs(get16(p + 2)) == 2301 && ntohs(get16(p + 18)) == 2351);
    write_provider(p, lan);
    CHECK(!memcmp(p + 4, &lan.ip, 4) && !memcmp(p + 20, &lan.ip, 4));

    /* The receiver fills in the address the introduction came from. */
    uint8_t data[128];
    tDpAddress from = {htonl(0xc0a80101), 2300, 2350, DP_DIALECT};
    tDpPlayer player = {0};
    introduction(data, 0x1234, local);
    CHECK(read_player(&player, data, sizeof(data), from, 1));
    CHECK(player.address.ip == from.ip && player.address.tcp == 2301 && player.address.udp == 2351);
    introduction(data, 0x1234, lan);
    CHECK(read_player(&player, data, sizeof(data), from, 1) && player.address.ip == lan.ip);
}

/* A Microsoft host need not say that a machine is gone before it introduces
 * the next one at the same address. */
static void test_reused_address(void)
{
    odp_context* s = odp_create();
    CHECK(s);
    tDpAddress host = {htonl(0x7f000001), 2300, 2350, DP_DIALECT};
    tDpAddress reused = {htonl(0x7f000002), 2300, 2350, DP_DIALECT};
    uint8_t data[128];
    s->bJoined = 1;
    s->hostId = 70;
    s->systemId = 72;
    s->host = host;
    s->players[0].player.id = s->players[0].owner = 70;
    s->players[0].address = host;
    for (uint32_t id = 80; id < 90; id += 5)
    {
        introduction(data, id, reused);
        memcpy(data + 100, &reused.ip, 4); /* a loopback address on purpose */
        memcpy(data + 116, &reused.ip, 4);
        forward_join(s, data, sizeof(data));
        CHECK(machine(s, reused) && machine(s, reused)->owner == id);
    }
    CHECK(!lookup(s, 80));
    introduction(data, 95, host); /* never in place of the host */
    forward_join(s, data, sizeof(data));
    CHECK(!lookup(s, 95) && machine(s, host)->owner == 70);

    /* A player of the third machine at this address overtakes the host. */
    tDpStream* in = &s->rx[0];
    in->address = reused;
    introduction(in->data, 91, reused);
    put32(in->data, 0xfab00000u | 128);
    write_address(in->data + 4, 0, reused.tcp);
    memcpy(in->data + 20, "play", 4);
    put16(in->data + 24, DP_CREATE);
    put16(in->data + 26, DP_DIALECT);
    put32(in->data + 52, 8);
    put32(in->data + 80, 90);
    in->used = 128;
    CHECK(parse_stream(s, in) && in->used == 128 && !lookup(s, 91));
    introduction(data, 90, reused);
    memcpy(data + 100, &reused.ip, 4);
    memcpy(data + 116, &reused.ip, 4);
    forward_join(s, data, sizeof(data));
    CHECK(parse_stream(s, in) && !in->used && lookup(s, 91) && lookup(s, 91)->owner == 90);

    /* One machine cannot announce more players than an application expects. */
    for (uint32_t id = 100; id < 100 + ODP_MAX_PLAYERS * 2; ++id)
    {
        introduction(data, id, reused);
        put32(data + 52, 8);
        put32(data + 80, 90);
        accept_player(s, machine(s, reused), data, sizeof(data));
    }
    CHECK(odp_players(s, NULL, 0) == ODP_MAX_PLAYERS);
    s->systemId = 0; /* do not say goodbye */
    odp_close(s);
}

/* The host's connection breaks while a guest is busy, and it opens another.
 * The guest reads the older news first, wherever the new stream ended up. */
static void test_older_stream_first(void)
{
    tPeer host = arrive(), guest = arrive();
    odp_context* s = guest.s;
    tDpAddress from = {htonl(0x7f000001), host.s->local.tcp, host.s->local.udp, DP_DIALECT};
    tDpAddress to = {htonl(0x7f000001), s->local.tcp, s->local.udp, DP_DIALECT};
    s->bJoined = 1;
    s->hostId = 70;
    s->systemId = 72;
    s->host = from;
    s->players[0].player.id = s->players[0].owner = 70;
    s->players[0].address = from;
    s->players[0].seen = s->players[0].ping = now_ms();

    /* The first stream gets the second place, and the first one is free again. */
    tDpStream visitor = {.fd = DP_INVALID_SOCKET};
    CHECK(open_stream(&visitor, to));
    while (s->rx[0].fd == DP_INVALID_SOCKET) { accept_streams(s); sleep_ms(2); }
    tDpPlayer made[3];
    memset(made, 0, sizeof(made));
    for (int i = 0; i < 3; ++i)
    {
        made[i].player.id = made[i].owner = 80 + i;
        made[i].address = to;
        made[i].address.tcp = i ? 2341 : 2340;
    }
    CHECK(announce(host.s, to, DP_FORWARD, &made[0]));
    while (!lookup(s, 80)) { pump(host.s); pump(s); sleep_ms(2); }
    drop(&visitor);
    while (s->rx[0].fd != DP_INVALID_SOCKET) { pump(s); sleep_ms(2); }

    /* 81 crashed. 82 is at the same address now. */
    for (int i = 1; i < 3; ++i)
    {
        CHECK(announce(host.s, to, DP_FORWARD, &made[i]));
        for (uint32_t start = now_ms(); now_ms() - start < 60; sleep_ms(2)) pump(host.s);
        for (int j = 0; i == 1 && j < DP_STREAMS; ++j) drop(&host.s->tx[j]);
    }
    pump(s);
    CHECK(s->rx[0].fd != DP_INVALID_SOCKET);
    CHECK(!lookup(s, 81) && lookup(s, 82));
    s->systemId = 0; /* nobody expects a goodbye */
    odp_close(s);
    odp_close(host.s);
}

/* A network without a route to the address is a search without a result. */
static void test_unreachable(void)
{
    odp_context* s = odp_create();
    odp_session found;
    CHECK(s && odp_find(s, "127.0.0.1", app, &found) == 0);
    socket_close(s->datagram);
    s->datagram = DP_INVALID_SOCKET;
    s->queryTime -= 2000;
    CHECK(odp_find(s, "127.0.0.1", app, &found) == 0);
    odp_close(s);
}

int main(void)
{
    test_local_address();
    test_reused_address();
    test_older_stream_first();
    test_unreachable();
    test_password_search();
    test_restart();
    test_changed_port(DP_DX5, 0);
    test_changed_port(DP_DX5, 1);
    test_changed_port(DP_DIALECT, 0);
    test_changed_port(DP_DIALECT, 1);
    test_unfinished_join();
    test_abandoned_join();
    test_cd_queue();
    test_slow_join();
    test_introductions();
    test_predecessor();
    test_dismissal();
    test_repeated_requests();
    test_simultaneous_joins();
    test_early_visitor();
    test_departure_during_join();
    test_cut_off_guest(0);
    test_cut_off_guest(1);
    test_full_game();
    test_closed_port();
    test_lost_guest();
    test_busy_guest();
    puts("Passed returns after a crash, busy, lost and cut off guests, unfinished, abandoned, slow");
    puts("and simultaneous joins, departures, dismissals, full games, searches with a password and");
    puts("local players.");
    return 0;
}
