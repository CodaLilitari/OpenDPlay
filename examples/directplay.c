/* Independent reference peer for the installed Microsoft DirectPlay provider.
 * See LICENSE, LICENSE-ADDENDUM.md and NOTICE. */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <objbase.h>
#include <dplay.h>
#include <dplobby.h>
#include <stdio.h>
#include <string.h>

static const GUID app = {0x2e5dad38,0x27de,0x4d22,{0xa5,0x19,0x91,0x06,0x9d,0x60,0x3f,0xb3}};

static BOOL CALLBACK listing(LPCDPSESSIONDESC2 s, LPDWORD timeout, DWORD flags, LPVOID arg)
{
    DPSESSIONDESC2* game = arg;
    (void)timeout;
    (void)flags;
    if (s) game->guidInstance = s->guidInstance;
    return FALSE;
}

#define TRY(call) do { HRESULT hr_ = (call); if (FAILED(hr_)) { \
    fprintf(stderr, "%s failed (0x%08lx)\n", #call, (unsigned long)hr_); goto done; \
} } while (0)

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "Usage: %s host | HOST_IPV4\n", argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    int host = !strcmp(argv[1], "host");
    IDirectPlay3A* dp = NULL;
    IDirectPlayLobby2A* lobby = NULL;
    DPCOMPOUNDADDRESSELEMENT elements[2] = {
        {DPAID_ServiceProvider, sizeof(GUID), (void*)&DPSPGUID_TCPIP},
        {DPAID_INet, (DWORD)strlen(argv[1]) + 1, argv[1]}
    };
    BYTE address[4096];
    DWORD size = sizeof(address);
    DPID me = 0;
    DPSESSIONDESC2 game = {0};
    DPNAME name = {0};
    int hello = 0, reply = 0, opened = 0, result = 1;
    if (FAILED(CoInitialize(NULL))) return 1;
    TRY(CoCreateInstance(&CLSID_DirectPlay, NULL, CLSCTX_INPROC_SERVER,
                         &IID_IDirectPlay3A, (void**)&dp));
    TRY(CoCreateInstance(&CLSID_DirectPlayLobby, NULL, CLSCTX_INPROC_SERVER,
                         &IID_IDirectPlayLobby2A, (void**)&lobby));
    TRY(IDirectPlayLobby_CreateCompoundAddress(lobby, elements, host ? 1 : 2, address, &size));
    TRY(IDirectPlay3_InitializeConnection(dp, address, 0));
    game.dwSize = sizeof(game);
    game.guidApplication = app;
    if (host)
    {
        game.dwFlags = DPSESSION_KEEPALIVE | DPSESSION_NODATAMESSAGES;
        game.dwMaxPlayers = 4;
        game.lpszSessionNameA = "OpenDPlay";
    }
    else
    {
        GUID zero = {0};
        for (int i = 0; i < 4 && IsEqualGUID(&game.guidInstance, &zero); ++i)
            TRY(IDirectPlay3_EnumSessions(dp, &game, 1600, listing, &game, DPENUMSESSIONS_ALL));
        if (IsEqualGUID(&game.guidInstance, &zero))
        {
            fputs("No matching session\n", stderr);
            goto done;
        }
    }
    TRY(IDirectPlay3_Open(dp, &game, host ? DPOPEN_CREATE : DPOPEN_JOIN));
    opened = 1;
    name.dwSize = sizeof(name);
    name.lpszShortNameA = "Windows";
    TRY(IDirectPlay3_CreatePlayer(dp, &me, &name, NULL, NULL, 0, 0));
    printf("%s as %lu\n", host ? "Hosting" : "Joined", (unsigned long)me);
    DWORD start = GetTickCount(), last = start - 1000;
    while (GetTickCount() - start < (host ? 45000u : 10000u))
    {
        BYTE data[4096];
        DPID from, to;
        DWORD length = sizeof(data);
        HRESULT hr = IDirectPlay3_Receive(dp, &from, &to, DPRECEIVE_ALL, data, &length);
        if (hr != DPERR_NOMESSAGES)
        {
            TRY(hr);
            if (from != DPID_SYSMSG && from != me && length == 5)
            {
                if (!memcmp(data, "hello", 5))
                {
                    ++hello;
                    IDirectPlay3_Send(dp, me, from, 0, "reply", 5);
                }
                if (!memcmp(data, "reply", 5))
                {
                    ++reply;
                    printf("Reply from %lu\n", (unsigned long)from);
                }
            }
        }
        if (GetTickCount() - last >= 1000)
        {
            last = GetTickCount();
            IDirectPlay3_Send(dp, me, DPID_ALLPLAYERS, 0, "hello", 5);
        }
        Sleep(5);
    }
    printf("Received %d broadcasts and %d directed replies\n", hello, reply);
    result = hello && reply ? 0 : 1;
done:
    if (me) IDirectPlay3_DestroyPlayer(dp, me);
    if (opened) IDirectPlay3_Close(dp);
    if (lobby) IDirectPlayLobby_Release(lobby);
    if (dp) IDirectPlay3_Release(dp);
    CoUninitialize();
    return result;
}
