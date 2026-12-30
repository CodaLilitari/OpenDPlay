/* One player on Microsoft's DirectPlay for run.ps1. Build it for 32-bit x86.
 * See LICENSE, LICENSE-ADDENDUM.md and NOTICE. */
#define COBJMACROS
#include "actor.h"
#include <initguid.h>
#include <objbase.h>
#include <dplay.h>
#include <dplobby.h>

static BOOL CALLBACK listing(LPCDPSESSIONDESC2 s, LPDWORD timeout, DWORD flags, LPVOID arg)
{
    DPSESSIONDESC2* game = arg;
    (void)timeout;
    (void)flags;
    if (!s) return FALSE;
    game->guidInstance = s->guidInstance;
    return TRUE;
}

#define TRY(call) do { HRESULT hr_ = (call); if (FAILED(hr_)) { \
    say("failed 0x%08lx %s", (unsigned long)hr_, #call); goto done; \
} } while (0)

int main(int argc, char** argv)
{
    tActor a;
    if (!actor_arguments(&a, argc, argv)) return 2;
    IDirectPlay3A* dp = NULL;
    IDirectPlayLobby2A* lobby = NULL;
    const char* target = a.address ? a.address : "";
    DPCOMPOUNDADDRESSELEMENT elements[2] = {
        {DPAID_ServiceProvider, sizeof(GUID), (void*)&DPSPGUID_TCPIP},
        {DPAID_INet, (DWORD)strlen(target) + 1, (void*)target}
    };
    BYTE address[4096], data[4096];
    DWORD size = sizeof(address), start = GetTickCount();
    DPID me = 0;
    DPSESSIONDESC2 game = {0};
    DPNAME name = {0};
    int opened = 0, result = 1;
    if (FAILED(CoInitialize(NULL))) return 1;
    TRY(CoCreateInstance(&CLSID_DirectPlay, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlay3A, (void**)&dp));
    TRY(CoCreateInstance(&CLSID_DirectPlayLobby, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectPlayLobby2A, (void**)&lobby));
    TRY(IDirectPlayLobby_CreateCompoundAddress(lobby, elements, a.address ? 2 : 1, address, &size));
    TRY(IDirectPlay3_InitializeConnection(dp, address, 0));
    game.dwSize = sizeof(game);
    memcpy(&game.guidApplication, actor_app, 16);
    game.lpszPasswordA = (LPSTR)a.password;
    if (!a.address)
    {
        game.dwFlags = DPSESSION_KEEPALIVE | DPSESSION_NODATAMESSAGES;
        game.dwMaxPlayers = a.places;
        game.lpszSessionNameA = (LPSTR)"Actors";
    }
    else
    {
        /* Search like Jedi Knight, with the password when there is one. */
        const DWORD all = 0x42; /* DPENUMSESSIONS_ALL and PASSWORDREQUIRED */
        GUID zero = {0};
        for (int i = 0; i < 4 && IsEqualGUID(&game.guidInstance, &zero); ++i)
            TRY(IDirectPlay3_EnumSessions(dp, &game, 1600, listing, &game, all));
        if (IsEqualGUID(&game.guidInstance, &zero))
        {
            say("failed, no session found");
            goto done;
        }
    }
    start = GetTickCount();
    TRY(IDirectPlay3_Open(dp, &game, a.address ? DPOPEN_JOIN : DPOPEN_CREATE));
    opened = 1;
    name.dwSize = sizeof(name);
    name.lpszShortNameA = (LPSTR)a.name;
    TRY(IDirectPlay3_CreatePlayer(dp, &me, &name, NULL, NULL, 0, 0));
    say("in %lu after %lu ms", (unsigned long)me, (unsigned long)(GetTickCount() - start));
    start = GetTickCount();
    while (GetTickCount() - start < a.duration)
    {
        DPID from, to;
        DWORD length = sizeof(data);
        char text[40];
        HRESULT hr;
        while ((hr = IDirectPlay3_Receive(dp, &from, &to, DPRECEIVE_ALL, data, &length)) == DP_OK)
        {
            if (from == DPID_SYSMSG)
            {
                const DPMSG_CREATEPLAYERORGROUP* made = (const void*)data;
                const DPMSG_DESTROYPLAYERORGROUP* gone = (const void*)data;
                if (made->dwType == DPSYS_CREATEPLAYERORGROUP) say("+ %lu", (unsigned long)made->dpId);
                if (made->dwType == DPSYS_DESTROYPLAYERORGROUP) say("- %lu", (unsigned long)gone->dpId);
                if (made->dwType == DPSYS_SESSIONLOST) say("lost");
            }
            else if (from != me && actor_message(&a, from, (const char*)data, length, text))
                IDirectPlay3_Send(dp, me, from, 0, text, (DWORD)strlen(text));
            length = sizeof(data);
        }
        if (hr != DPERR_NOMESSAGES) TRY(hr);
        if (actor_turn(&a, start))
        {
            snprintf(text, sizeof(text), "?%s", a.name);
            IDirectPlay3_Send(dp, me, DPID_ALLPLAYERS, 0, text, (DWORD)strlen(text));
        }
        Sleep(5);
    }
    result = 0;
done:
    if (me) IDirectPlay3_DestroyPlayer(dp, me);
    if (opened) IDirectPlay3_Close(dp);
    if (lobby) IDirectPlayLobby_Release(lobby);
    if (dp) IDirectPlay3_Release(dp);
    CoUninitialize();
    if (!result) say("done");
    return result;
}
