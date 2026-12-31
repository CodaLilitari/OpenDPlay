/* Three independent TCP/IP peers using only the installed interface.
 * See LICENSE, LICENSE-ADDENDUM.md and NOTICE. */
#define _POSIX_C_SOURCE 200809L
#include "opendplay.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <poll.h>
#include <time.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test); abort(); \
} } while (0)

static const uint16_t password[] = {'c','a','f',0xe9,0};
static const uint16_t wrong[] = {'C',0};
static const uint16_t guest[] = {'G','u','e','s','t',0};
static const uint16_t name[] = {'L','o','c','a','l',0};
static const odp_session game = {
    .application = {0x23,0xe3,0x9c,0x86,0xa4,0xcb,0x05,0x46,0xbc,0xe4,0x19,0xd9,0xc3,0x28,0xf4,0x7b},
    .name = {'L','o','o','p','b','a','c','k',0},
    .max_players = 3,
    .user = {42, 0x12340001, 0x89abcdef, 100}
};

static uint32_t tick(void)
{
#ifdef _WIN32
    return GetTickCount();
#else
    struct timespec t;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return (uint32_t)t.tv_sec * 1000u + t.tv_nsec / 1000000;
#endif
}

static void pause_briefly(void)
{
#ifdef _WIN32
    Sleep(1);
#else
    poll(NULL, 0, 2);
#endif
}

/* Run distinct host and peer contexts from a single event loop. */
static uint32_t connect_peer(odp_context* host, odp_context* first, odp_context* c,
                             const uint16_t* supplied, int expected)
{
    odp_session entry;
    uint32_t start = tick(), id = 0, host_join = 0, first_join = 0;
    int discovered = 0, status = ODP_PENDING;
    do
    {
        odp_event e;
        odp_event_kind kind = odp_poll(host, &e);
        if (kind == ODP_PLAYER_JOINED) host_join = e.player;
        else CHECK(kind == ODP_IDLE);
        if (first)
        {
            kind = odp_poll(first, &e);
            if (kind == ODP_PLAYER_JOINED) first_join = e.player;
            else CHECK(kind == ODP_IDLE);
        }
        if (!discovered)
        {
            int r = odp_find(c, "127.0.0.1", game.application, &entry);
            CHECK(r >= 0);
            if (r)
            {
                CHECK(!memcmp(entry.user, game.user, sizeof(game.user)));
                CHECK(!memcmp(entry.name, game.name, sizeof(game.name)));
                CHECK(entry.max_players == 3);
                CHECK(entry.flags & ODP_PASSWORD_REQUIRED);
                CHECK(odp_join_start(c, game.instance, supplied, guest) == ODP_E_STATE);
                discovered = 1;
                status = odp_join_start(c, entry.instance, supplied, guest);
                if (status == ODP_OK) status = ODP_PENDING;
            }
        }
        else if (status == ODP_PENDING) status = odp_join_poll(c, &id);
        // It has joined, but its introduction may still wait for a connection.
        else CHECK(odp_poll(c, &e) == ODP_IDLE);

        if (status < 0) break;
        CHECK(tick() - start < 10000);
        pause_briefly();
    } while (status == ODP_PENDING || !host_join || (first && !first_join));

    CHECK(status == expected && host_join == id);
    if (first) CHECK(first_join == id);
    return id;
}

static void expect(odp_context* ctx, odp_event_kind expected, uint32_t who, const void* payload, size_t size)
{
    uint32_t start = tick();
    odp_event event;
    odp_event_kind kind;
    while ((kind = odp_poll(ctx, &event)) == ODP_IDLE)
    {
        CHECK(tick() - start < 2000);
        pause_briefly();
    }
    CHECK(kind == expected);
    if (who) CHECK(event.player == who);
    CHECK(event.size == size);
    if (size) CHECK(!memcmp(event.data, payload, size));
}

/* All three clients choose the same listing before the host has seen
 * a single join. Exactly two slots are available. Both winners need to
 * know each other as well as the host. */
static void simultaneous_joins(void)
{
    odp_context* host = odp_create();
    odp_context* client[3];
    uint32_t h, ids[3] = {0}, start = tick();
    int status[3] = {ODP_PENDING, ODP_PENDING, ODP_PENDING};
    odp_session found[3];
    int ready[3] = {0};
    odp_event e;
    CHECK(host && odp_host(host, &game, NULL, name, &h) == ODP_OK);
    for (int i = 0; i < 3; ++i)
    {
        client[i] = odp_create();
        CHECK(client[i]);
    }
    do
    {
        CHECK(odp_poll(host, &e) == ODP_IDLE);
        for (int i = 0; i < 3; ++i)
        {
            ready[i] = odp_find(client[i], "127.0.0.1", game.application, &found[i]);
            CHECK(ready[i] >= 0);
        }
        CHECK(tick() - start < 4000);
        pause_briefly();
    } while (!ready[0] || !ready[1] || !ready[2]);
    for (int i = 0; i < 3; ++i)
        CHECK(odp_join_start(client[i], found[i].instance, NULL, guest) == ODP_OK);
    int winners[2], full = 0, count = 0, joined = 0;
    for (;;)
    {
        odp_event_kind kind = odp_poll(host, &e);
        if (kind == ODP_PLAYER_JOINED) ++joined;
        else CHECK(kind == ODP_IDLE);
        for (int i = 0; i < 3; ++i)
        {
            if (status[i] == ODP_PENDING)
            {
                status[i] = odp_join_poll(client[i], &ids[i]);
                if (status[i] == ODP_OK)
                {
                    CHECK(count < 2);
                    winners[count++] = i;
                }
                else if (status[i] == ODP_E_FULL) ++full;
                else CHECK(status[i] == ODP_PENDING);
            }
            if (status[i] == ODP_OK)
            {
                kind = odp_poll(client[i], &e);
                CHECK(kind == ODP_IDLE || kind == ODP_PLAYER_JOINED);
            }
        }
        if (joined == 2 && count == 2 && full == 1 &&
            odp_players(client[winners[0]], NULL, 0) == 3 &&
            odp_players(client[winners[1]], NULL, 0) == 3) break;
        CHECK(tick() - start < 7000);
        pause_briefly();
    }
    int a = winners[0], b = winners[1];
    CHECK(odp_send(client[b], ids[a], "ok", 2) == ODP_OK);
    expect(client[a], ODP_DATA, ids[b], "ok", 2);
    CHECK(odp_send(client[a], ids[b], "ok", 2) == ODP_OK);
    expect(client[b], ODP_DATA, ids[a], "ok", 2);
    for (int i = 0; i < 3; i++) odp_close(client[i]);
    odp_close(host);
}


/* One machine hosts for itself and for people who come another way. */
static uint32_t join_quietly(odp_context* host, odp_context* other, odp_context* c)
{
    odp_session entry;
    odp_event e;
    uint32_t id = 0, start = tick();
    int found = 0, joined = 0, met = !other, status = ODP_PENDING;
    while (status == ODP_PENDING || !joined || !met)
    {
        if (odp_poll(host, &e) == ODP_PLAYER_JOINED) joined = 1;
        if (other && odp_poll(other, &e) == ODP_PLAYER_JOINED) met = 1;
        if (!found)
        {
            found = odp_find(c, "127.0.0.1", game.application, &entry);
            CHECK(found >= 0);
            if (found) CHECK(odp_join_start(c, entry.instance, NULL, guest) == ODP_OK);
        }
        else if (status == ODP_PENDING) status = odp_join_poll(c, &id);
        else CHECK(odp_poll(c, &e) == ODP_IDLE);
        CHECK(status >= 0 && tick() - start < 10000);
        pause_briefly();
    }
    return id;
}

static int knows(odp_context* c, uint32_t id)
{
    odp_player list[ODP_MAX_PLAYERS];
    size_t n = odp_players(c, list, ODP_MAX_PLAYERS);
    for (size_t i = 0; i < n; ++i)
        if (list[i].id == id) return 1;
    return 0;
}

static void hear(odp_context* c, uint32_t from, uint32_t to, const char* text)
{
    uint32_t start = tick();
    odp_event e;
    odp_event_kind kind;
    while ((kind = odp_poll(c, &e)) == ODP_IDLE)
    {
        CHECK(tick() - start < 2000);
        pause_briefly();
    }
    CHECK(kind == ODP_DATA && e.player == from && e.recipient == to);
    CHECK(e.size == strlen(text) && !memcmp(e.data, text, e.size));
}

static void several_own_players(void)
{
    odp_session roomy = game;
    odp_context *host = odp_create(), *one = odp_create(), *two = odp_create(), *stranger = odp_create();
    uint32_t h, a, b, c, d, id, first, second;
    odp_event e;
    CHECK(host && one && two && stranger);
    roomy.max_players = 8;
    CHECK(odp_add_player(host, name, &a) == ODP_E_STATE);
    CHECK(odp_host(host, &roomy, NULL, name, &h) == ODP_OK);
    CHECK(odp_add_player(host, name, &a) == ODP_OK && odp_add_player(host, name, &b) == ODP_OK);
    CHECK(h != a && a != b && odp_players(host, NULL, 0) == 3);

    /* A newcomer finds them in the roster. One who is there hears about it. */
    first = join_quietly(host, NULL, one);
    CHECK(odp_players(one, NULL, 0) == 4 && knows(one, h) && knows(one, a) && knows(one, b));
    CHECK(odp_add_player(one, name, &id) == ODP_E_STATE && odp_remove_player(one, a) == ODP_E_STATE);
    CHECK(odp_add_player(host, name, &c) == ODP_OK);
    expect(one, ODP_PLAYER_JOINED, c, NULL, 0);

    /* Messages name both ends. A broadcast arrives once. */
    CHECK(odp_send(one, a, "to a", 4) == ODP_OK);
    hear(host, first, a, "to a");
    CHECK(odp_send(one, h, "to host", 7) == ODP_OK);
    hear(host, first, h, "to host");
    CHECK(odp_send(one, ODP_ALL_PLAYERS, "to all", 6) == ODP_OK);
    hear(host, first, ODP_ALL_PLAYERS, "to all");
    for (int i = 0; i < 50; ++i, pause_briefly()) CHECK(odp_poll(host, &e) == ODP_IDLE);
    CHECK(odp_send_from(host, b, first, "from b", 6) == ODP_OK);
    hear(one, b, first, "from b");
    CHECK(odp_send_from(host, c, ODP_ALL_PLAYERS, "from c", 6) == ODP_OK);
    hear(one, c, ODP_ALL_PLAYERS, "from c");
    CHECK(odp_send_from(host, first, ODP_ALL_PLAYERS, "x", 1) == ODP_E_NO_PLAYER);
    CHECK(odp_send_from(host, a, b, "x", 1) == ODP_E_NO_PLAYER);

    /* One leaves, and a new one never takes its number. */
    CHECK(odp_remove_player(host, h) == ODP_E_STATE && odp_remove_player(host, first) == ODP_E_NO_PLAYER);
    CHECK(odp_remove_player(host, a) == ODP_OK && odp_remove_player(host, a) == ODP_E_NO_PLAYER);
    expect(one, ODP_PLAYER_LEFT, a, NULL, 0);
    CHECK(odp_send(one, a, "x", 1) == ODP_E_NO_PLAYER);
    CHECK(odp_add_player(host, name, &d) == ODP_OK && d != a);
    expect(one, ODP_PLAYER_JOINED, d, NULL, 0);

    second = join_quietly(host, one, two);
    CHECK(odp_players(two, NULL, 0) == 6 && !knows(two, a) && knows(two, b) && knows(two, d));
    CHECK(odp_send(two, d, "to d", 4) == ODP_OK);
    hear(host, second, d, "to d");

    /* They count towards the limit of the session. */
    CHECK(odp_add_player(host, name, &id) == ODP_OK && odp_add_player(host, name, &id) == ODP_OK);
    CHECK(odp_add_player(host, name, &id) == ODP_E_FULL);

    /* All of them go with their host. */
    odp_close(host);
    uint32_t start = tick();
    while (odp_players(one, NULL, 0) != 2)
    {
        odp_poll(one, &e);
        CHECK(tick() - start < 2000);
        pause_briefly();
    }
    odp_close(stranger);
    odp_close(two);
    odp_close(one);
}

int main(void)
{
    odp_context* host = odp_create();
    odp_context* a = odp_create();
    odp_context* b = odp_create();
    CHECK(host && a && b);
    uint32_t h = 0, unused;
    odp_session entry = game;
    entry.max_players = ODP_MAX_PLAYERS + 1;
    CHECK(odp_host(host, &entry, password, name, &h) == ODP_E_ARGUMENT);
    CHECK(odp_host(host, &game, password, name, &h) == ODP_OK);
    CHECK(h && h != 1);
    CHECK(odp_host(host, &game, password, name, &unused) == ODP_E_STATE);
    CHECK(odp_find(a, "invalid", game.application, &entry) == ODP_E_ARGUMENT);
    CHECK(odp_join(a, game.instance, password, guest, &unused) == ODP_E_STATE);
    uint8_t other[16] = {1};
    CHECK(odp_find(a, "127.0.0.1", other, &entry) == 0);
    odp_event e;
    CHECK(odp_poll(host, &e) == ODP_IDLE);
    CHECK(odp_find(a, "127.0.0.1", other, &entry) == 0);

    CHECK(!connect_peer(host, NULL, a, wrong, ODP_E_PASSWORD));
    CHECK(odp_players(host, NULL, 0) == 1);
    odp_close(a);
    a = odp_create();
    CHECK(a);
    uint32_t first = connect_peer(host, NULL, a, password, ODP_OK);
    uint32_t second = connect_peer(host, a, b, password, ODP_OK);
    CHECK(first && second && h != first && h != second && first != second);
    CHECK(odp_players(host, NULL, 0) == 3);
    CHECK(odp_players(a, NULL, 0) == 3);
    odp_player roster[3];
    CHECK(odp_players(b, roster, 3) == 3);
    CHECK(roster[0].id == h && !memcmp(roster[0].name, name, sizeof(name)));
    CHECK(odp_send(host, h, "x", 1) == ODP_E_NO_PLAYER);
    CHECK(odp_send(host, first, "x", ODP_MAX_DATA + 1) == ODP_E_ARGUMENT);

    uint8_t data[ODP_MAX_DATA];
    for (size_t i = 0; i < sizeof(data); ++i) data[i] = (uint8_t)i;
    CHECK(odp_send(a, second, data, sizeof(data)) == ODP_OK);
    expect(b, ODP_DATA, first, data, sizeof(data));
    CHECK(odp_poll(host, &e) == ODP_IDLE);
    CHECK(odp_send(b, ODP_ALL_PLAYERS, data, 57) == ODP_OK);
    expect(host, ODP_DATA, second, data, 57);
    expect(a, ODP_DATA, second, data, 57);
    CHECK(odp_poll(b, &e) == ODP_IDLE);
    CHECK(odp_send(host, first, data, 11) == ODP_OK);
    expect(a, ODP_DATA, h, data, 11);

    odp_context* c = odp_create();
    CHECK(c && !connect_peer(host, a, c, password, ODP_E_FULL));
    odp_close(c);
    odp_close(b);
    expect(host, ODP_PLAYER_LEFT, second, NULL, 0);
    expect(a, ODP_PLAYER_LEFT, second, NULL, 0);
    CHECK(odp_send(host, second, data, 1) == ODP_E_NO_PLAYER);
    entry = game;
    entry.flags = ODP_JOIN_DISABLED;
    CHECK(odp_update(host, &entry) == ODP_OK);
    b = odp_create();
    CHECK(b && !connect_peer(host, a, b, password, ODP_E_FULL));
    odp_close(b);
    CHECK(odp_update(host, &game) == ODP_OK);
    b = odp_create();
    CHECK(b);
    uint32_t again = connect_peer(host, a, b, password, ODP_OK);
    CHECK(again && again != second);
    CHECK(odp_send(b, first, data, 22) == ODP_OK);
    expect(a, ODP_DATA, again, data, 22);

    odp_close(host);
    expect(a, ODP_PLAYER_LEFT, h, NULL, 0);
    expect(a, ODP_SESSION_LOST, 0, NULL, 0);
    CHECK(odp_send(a, again, data, 1) == ODP_E_STATE);
    odp_close(a);
    odp_close(b);
    odp_close(NULL);
    simultaneous_joins();
    several_own_players();
    puts("Passed discovery, passwords, concurrent joins, capacity, directed and broadcast data, leave/rejoin and host loss.");
    return 0;
}
