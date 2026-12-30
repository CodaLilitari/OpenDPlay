/* Shared by the OpenDPlay and Microsoft actors. Each says "?NAME" to everybody
 * twice a second and answers "!NAME" to whoever said it. Every line goes to
 * run.ps1, which decides what should have happened.
 * See LICENSE, LICENSE-ADDENDUM.md and NOTICE. */
#ifndef ACTOR_H
#define ACTOR_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A GUID of this test's own, in Windows memory order. */
static const unsigned char actor_app[16] = {
    0x91,0x6c,0x2f,0x5a,0xe7,0x03,0x4d,0x48,0xb2,0x5e,0x0d,0x71,0xc9,0x36,0x8a,0xf4
};

typedef struct sActor
{
    const char* name;
    const char* address; /* NULL to host */
    const char* password; /* NULL for none */
    const char* act; /* something an OpenDPlay actor does once */
    DWORD duration, places, pauseAt, pauseFor, actAt, last;
    DWORD heard[64];
} tActor;

/* One write per line. PowerShell opens the file without a cache. */
static void say(const char* format, ...)
{
    char line[200];
    DWORD written;
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof(line) - 1, format, args);
    va_end(args);
    if (n < 0) return;
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    line[n++] = '\n';
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, (DWORD)n, &written, NULL);
}

/* NAME host|ADDRESS SECONDS [password WORD] [places N] [pause AT FOR]
 * [cut|dismiss|vanish AT] */
static int actor_arguments(tActor* a, int argc, char** argv)
{
    memset(a, 0, sizeof(*a));
    a->places = 8;
    int i = 4;
    if (argc >= i)
    {
        a->name = argv[1];
        if (strcmp(argv[2], "host")) a->address = argv[2];
        a->duration = 1000u * (DWORD)atoi(argv[3]);
        for (; i + 1 < argc; i += 2)
        {
            DWORD seconds = 1000u * (DWORD)atoi(argv[i + 1]);
            if (!strcmp(argv[i], "password")) a->password = argv[i + 1];
            else if (!strcmp(argv[i], "places")) a->places = seconds / 1000;
            else if (!strcmp(argv[i], "pause") && i + 2 < argc)
            {
                a->pauseAt = seconds;
                a->pauseFor = 1000u * (DWORD)atoi(argv[++i + 1]);
            }
            else if (!strcmp(argv[i], "cut") || !strcmp(argv[i], "dismiss") || !strcmp(argv[i], "vanish"))
            {
                a->act = argv[i];
                a->actAt = seconds;
            }
            else break;
        }
    }
    if (argc < 4 || i != argc)
    {
        fprintf(stderr, "Usage: %s NAME host|IPV4 SECONDS [password WORD] [places N] [pause AT FOR] [cut|dismiss|vanish AT]\n", argv[0]);
        return 0;
    }
    return 1;
}

/* Returns 1 with an answer to send back to the author. */
static int actor_message(tActor* a, DWORD from, const char* data, DWORD size, char reply[40])
{
    char text[40];
    if (size < 2 || size >= sizeof(text)) return 0;
    memcpy(text, data, size);
    text[size] = 0;
    if (text[0] == '?')
    {
        snprintf(reply, 40, "!%s", a->name);
        return 1;
    }
    if (text[0] == '!')
    {
        for (int i = 0; i < 64; ++i)
        {
            if (a->heard[i] == from) break;
            if (a->heard[i]) continue;
            a->heard[i] = from;
            say("answer %s %lu", text + 1, (unsigned long)from);
            break;
        }
    }
    return 0;
}

/* Returns 1 when it is time to say something. Also stops the world, once. */
static int actor_turn(tActor* a, DWORD start)
{
    DWORD now = GetTickCount();
    if (a->pauseFor && now - start >= a->pauseAt)
    {
        say("pause");
        Sleep(a->pauseFor);
        a->pauseFor = 0;
        say("resume");
        now = GetTickCount();
    }
    if (now - a->last < 500) return 0;
    a->last = now;
    return 1;
}
#endif
