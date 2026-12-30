/* One OpenDPlay player for run.ps1. Includes the source privately to act as if
 * something had gone wrong. See LICENSE, LICENSE-ADDENDUM.md and NOTICE. */
#include "../../src/opendplay.c"
#include "actor.h"

static void widen(uint16_t out[32], const char* in)
{
    int i = 0;
    memset(out, 0, 64);
    for (; in && in[i] && i < 31; ++i) out[i] = (unsigned char)in[i];
}

/* What is left of a long network failure once it is over. Nobody can tell which
 * introductions got through, so all of them are due again. */
static void cut(odp_context* s)
{
    for (int i = 0; i < DP_STREAMS; ++i)
    {
        if (s->tx[i].fd == DP_INVALID_SOCKET) continue;
        broken(s, s->tx[i].address, 1);
        drop(&s->tx[i]);
    }
    for (int i = 0; s->bHost && i < DP_RECORDS; ++i)
        for (int j = 0; j < DP_RECORDS; ++j)
            if (i != j && is_remote(s, &s->players[i]) && is_remote(s, &s->players[j]))
                s->players[i].unaware |= UINT64_C(1) << j;
}

/* The host gives up on everybody. */
static void dismiss_all(odp_context* s)
{
    for (int i = 0; i < DP_RECORDS; ++i)
    {
        if (!is_remote(s, &s->players[i])) continue;
        tDpAddress address = s->players[i].address;
        expel(s, s->players[i].owner);
        dismiss(s, address);
    }
}

/* The host is told that this guest leaves. The guest does not know that. */
static void vanish(odp_context* s)
{
    uint8_t packet[48] = {0};
    put32(packet + 32, s->playerId);
    control(s, s->host, DP_DELETE, packet, sizeof(packet));
    put32(packet + 32, s->systemId);
    control(s, s->host, DP_DELETE, packet, sizeof(packet));
}

int main(int argc, char** argv)
{
    tActor a;
    if (!actor_arguments(&a, argc, argv)) return 2;
    uint16_t name[32], password[32];
    uint32_t me = 0;
    int status;
    odp_context* ctx = odp_create();
    odp_session game = {.name = {'A','c','t','o','r','s',0}, .max_players = a.places};
    memcpy(game.application, actor_app, 16);
    widen(name, a.name);
    widen(password, a.password);
    if (!ctx) return 1;
    DWORD start = GetTickCount();
    if (!a.address) status = odp_host(ctx, &game, password, name, &me);
    else
    {
        while (!(status = odp_find(ctx, a.address, actor_app, &game)) && GetTickCount() - start < 8000)
            Sleep(10);
        start = GetTickCount();
        if (status == 1) status = odp_join(ctx, game.instance, password, name, &me);
        else if (!status) status = ODP_E_TIMEOUT;
    }
    if (status != ODP_OK)
    {
        say("failed %d", status);
        odp_close(ctx);
        return 1;
    }
    say("in %lu after %lu ms", (unsigned long)me, (unsigned long)(GetTickCount() - start));
    for (size_t i = 0; i < ctx->previousCount; ++i)
        if (odp_is_previous_player(ctx, ctx->previous[i]))
            say("previous %lu", (unsigned long)ctx->previous[i]);
    start = GetTickCount();
    while (GetTickCount() - start < a.duration)
    {
        odp_event e;
        odp_event_kind kind;
        char text[40];
        while ((kind = odp_poll(ctx, &e)) != ODP_IDLE)
        {
            if (kind == ODP_PLAYER_JOINED) say("+ %lu", (unsigned long)e.player);
            if (kind == ODP_PLAYER_LEFT)
            {
                say("- %lu", (unsigned long)e.player);
                if (odp_is_previous_player(ctx, e.player))
                    say("previous %lu", (unsigned long)e.player);
            }
            if (kind == ODP_SESSION_LOST) say("lost");
            if (kind == ODP_DATA && actor_message(&a, e.player, (const char*)e.data, (DWORD)e.size, text))
                odp_send(ctx, e.player, text, strlen(text));
        }
        if (a.act && GetTickCount() - start >= a.actAt)
        {
            say("%s", a.act);
            if (!strcmp(a.act, "cut")) cut(ctx);
            else if (!strcmp(a.act, "dismiss")) dismiss_all(ctx);
            else vanish(ctx);
            a.act = NULL;
            memset(a.heard, 0, sizeof(a.heard)); /* and report answers again */
        }
        if (actor_turn(&a, start))
        {
            snprintf(text, sizeof(text), "?%s", a.name);
            odp_send(ctx, ODP_ALL_PLAYERS, text, strlen(text));
        }
        Sleep(5);
    }
    odp_close(ctx);
    say("done");
    return 0;
}
