/* Synthetic stream fragments for the DirectX 5 and DirectPlay 4 protocols.
 * Compile the parser privately to test ordering without network timing or
 * a test-only public API. No game resources or captured traffic are used.
 * See LICENSE, LICENSE-ADDENDUM.md and NOTICE. */
#include "../src/opendplay.c"

#include <stdio.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test); abort(); \
} } while (0)

static const uint32_t user_id = 0x90123456u;
static const uint32_t system_id = 0x90123455u;

/* Independent LE byte vectors. A v7 host on TCP port 3001 announces a new
 * machine listening on TCP 3002 and UDP 3003. That peer sends its user
 * record on its own connection. The name is a single UTF-16 code unit. */
static const uint8_t machine_record[128] = {
    0x80,0,0xb0,0xfa, 2,0,11,185,
    [20]='p','l','a','y', 8,0,7,0,
    [32]=0x55,0x34,0x12,0x90, [40]=28,
    [48]=80,0,0,0, 5,0,0,0, 0x55,0x34,0x12,0x90,
    [68]=32, [80]=0x55,0x34,0x12,0x90, 48,0,0,0, 7,
    [96]=2,0,11,186, 127,0,0,2, [112]=2,0,11,187, 127,0,0,2
};

static const uint8_t user_record[132] = {
    0x84,0,0xb0,0xfa, 2,0,11,186,
    [20]='p','l','a','y', 8,0,7,0,
    [32]=0x56,0x34,0x12,0x90, [40]=28,
    [48]=84,0,0,0, 8,0,0,0, 0x56,0x34,0x12,0x90, 4,
    [68]=32, [80]=0x55,0x34,0x12,0x90, 48,0,0,0, 7,
    [96]=0xe9,0,0,0, 2,0,11,186, [116]=2,0,11,187
};

static void feed(odp_context* s, tDpStream* in, const uint8_t* bytes, size_t n)
{
    CHECK(n <= sizeof(in->data) - in->used);
    memcpy(in->data + in->used, bytes, n);
    in->used += n;
    CHECK(parse_stream(s, in));
}

static void test_create(int user_first, size_t split, int later_host)
{
    odp_context* s = odp_create();
    CHECK(s);
    s->bJoined = 1;
    s->session.max_players = 3;
    s->hostId = 70;
    s->systemId = 72;
    s->host.ip = htonl(0x7f000001u);
    /* Both providers introduce a DX5 machine with CREATE. A later host
     * sends a v14 envelope carrying the newcomer's v7 provider record. */
    uint8_t intro[sizeof(machine_record) + 6] = {0};
    size_t length = later_host ? sizeof(intro) : sizeof(machine_record);
    memcpy(intro, machine_record, sizeof(machine_record));
    if (later_host)
    {
        intro[0] = sizeof(intro);
        intro[6] = 8;
        intro[7] = 252;
        intro[26] = 14;
    }
    s->host.version = later_host ? DP_DIALECT : DP_DX5;
    s->host.tcp = later_host ? 2300 : 3001;
    s->players[0].player.id = s->players[0].owner = s->hostId;
    s->players[0].address = s->host;
    tDpStream* server = &s->rx[0];
    tDpStream* peer = &s->rx[1];
    server->address.ip = s->host.ip;
    peer->address.ip = htonl(0x7f000002u);
    if (!user_first) feed(s, server, intro, length);

    feed(s, peer, user_record, split);
    CHECK(peer->used == split && !lookup(s, user_id));
    feed(s, peer, user_record + split, sizeof(user_record) - split);
    if (user_first)
    {
        CHECK(peer->used == sizeof(user_record) && s->pendingCount == 0);
        feed(s, server, intro, length);
        CHECK(parse_stream(s, peer));
    }
    CHECK(!peer->used && !server->used);
    CHECK(lookup(s, system_id) && lookup(s, user_id));
    CHECK(s->pendingCount == 1 && s->pending[0].id == user_id);
    odp_player player;
    CHECK(odp_players(s, &player, 1) == 1);
    CHECK(player.id == user_id && player.name[0] == 0xe9 && !player.name[1]);

    /* One send can contain two management frames. Repeated notifications
     * for an existing player must not produce duplicate join events. */
    uint8_t combined[sizeof(user_record) * 2];
    memcpy(combined, user_record, sizeof(user_record));
    memcpy(combined + sizeof(user_record), user_record, sizeof(user_record));
    feed(s, peer, combined, sizeof(combined));
    CHECK(!peer->used && s->pendingCount == 1 && odp_players(s, NULL, 0) == 1);
    s->systemId = 0; /* no sockets in this fixture */
    odp_close(s);
}

static void test_description(void)
{
    odp_context* s = odp_create();
    CHECK(s);
    s->host.ip = htonl(0x7f000001u);
    s->bQuery = 1;
    s->session.application[0] = 0x42;
    tDpStream* in = &s->rx[0];
    in->address.ip = s->host.ip;
    const uint8_t data[116] = {
        116,0,0xb0,0xfa, 2,0,8,252,
        [20]='p','l','a','y', 1,0,14,0,
        [28]=80, [32]=0xc0,4, [36]=0x23, [52]=0x42, [68]=8, [72]=2,
        [92]=1, [96]=2, [100]=3, [104]=4, [108]=92, [112]='A'
    };
    for (size_t i = 0; i < sizeof(data); ++i) feed(s, in, data + i, 1);
    CHECK(!in->used && s->bFound && s->host.tcp == 2300 && s->host.version == 14);
    CHECK(s->session.instance[0] == 0x23 && s->session.application[0] == 0x42);
    CHECK(s->session.name[0] == 'A' && !s->session.name[1]);
    CHECK(s->session.max_players == 8 && s->session.num_players == 2);
    CHECK(s->session.flags == 0x4c0);
    for (unsigned i = 0; i < 4; ++i) CHECK(s->session.user[i] == i + 1);
    odp_close(s);
}

int main(void)
{
    test_description();
    for (int order = 0; order <= 1; ++order)
    {
        for (int later_host = 0; later_host < 2; ++later_host)
        {
            test_create(order, 1, later_host);
            test_create(order, 27, later_host);
            test_create(order, sizeof(user_record) - 1, later_host);
        }
    }
    puts("Passed v7 and mixed peer ordering, v14 discovery, split and coalesced control frames.");
    return 0;
}
