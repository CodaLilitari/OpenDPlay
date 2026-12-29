/* A small standalone client and host. See LICENSE, LICENSE-ADDENDUM.md and NOTICE. */
#define _POSIX_C_SOURCE 200809L
#include <opendplay.h>

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static void pause_ms(unsigned n) { Sleep(n); }
static uint32_t tick(void) { return GetTickCount(); }
#else
#include <poll.h>
#include <time.h>
static void pause_ms(unsigned n) { poll(NULL, 0, (int)n); }
static uint32_t tick(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec * 1000u + ts.tv_nsec / 1000000;
}
#endif

/* 2e5dad38-27de-4d22-a519-91069d603fb3 in the provider's byte order. */
static const uint8_t app[16] = {
    0x38,0xad,0x5d,0x2e,0xde,0x27,0x22,0x4d,0xa5,0x19,0x91,0x06,0x9d,0x60,0x3f,0xb3
};
static const uint16_t name[] = {'N','a','t','i','v','e',0};

static int enter(odp_context* ctx, int host, const char* address, uint32_t* me)
{
    odp_session listing = {.name = {'O','p','e','n','D','P','l','a','y',0}, .max_players = 4};
    if (host)
    {
        memcpy(listing.application, app, sizeof(app));
        return odp_host(ctx, &listing, NULL, name, me);
    }
    uint32_t start = tick();
    while (tick() - start < 8000)
    {
        int result = odp_find(ctx, address, app, &listing);
        if (result < 0) return result;
        if (result == 1) return odp_join(ctx, listing.instance, NULL, name, me);
        pause_ms(10);
    }
    return ODP_E_TIMEOUT;
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "Usage: %s host | HOST_IPV4\n", argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    int host = !strcmp(argv[1], "host");
    odp_context* ctx = odp_create();
    if (!ctx) return 1;
    uint32_t me;
    int result = enter(ctx, host, argv[1], &me);
    if (result != ODP_OK)
    {
        fprintf(stderr, "Could not enter session (%d)\n", result);
        odp_close(ctx);
        return 1;
    }
    printf("%s as %" PRIu32 " with %u player(s)\n", host ? "Hosting" : "Joined",
           me, (unsigned)odp_players(ctx, NULL, 0));
    uint32_t start = tick(), last = start - 1000;
    int hello = 0, reply = 0, lost = 0;
    while (!lost && tick() - start < (host ? 45000u : 10000u))
    {
        odp_event e;
        odp_event_kind kind;
        while ((kind = odp_poll(ctx, &e)) != ODP_IDLE)
        {
            if (kind == ODP_SESSION_LOST) { lost = 1; break; }
            if (kind == ODP_PLAYER_JOINED) printf("Joined: %" PRIu32 "\n", e.player);
            if (kind == ODP_PLAYER_LEFT) printf("Left: %" PRIu32 "\n", e.player);
            if (kind != ODP_DATA || e.size != 5) continue;
            if (!memcmp(e.data, "hello", 5))
            {
                hello++;
                odp_send(ctx, e.player, "reply", 5);
            }
            if (!memcmp(e.data, "reply", 5))
            {
                reply++;
                printf("Reply from %" PRIu32 "\n", e.player);
            }
        }
        if (!lost && tick() - last >= 1000)
        {
            last = tick();
            odp_send(ctx, ODP_ALL_PLAYERS, "hello", 5);
        }
        pause_ms(5);
    }
    odp_close(ctx);
    printf("Received %d broadcasts and %d directed replies\n", hello, reply);
    return hello && reply ? 0 : 1;
}
