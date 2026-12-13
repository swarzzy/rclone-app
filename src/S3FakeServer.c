// s3-fake-server: a local S3 server for trying the app without a real bucket. rclone's serve s3 over in-memory
// objects, filled from a fixture (see S3Fixture.c), anonymous, until the process is killed.
//
// Usage: s3-fake-server.exe <fixture> <port>
// The app reaches it through a remote in its rclone.conf, see README.md.

#include "Base.h"
#include "Rclone.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <winhttp.h>

// NOTE: Copies of the Win32Platform.c page functions, which Memory.c calls; this exe leaves that file out.
void* sysReservePages(uptr size)
{
    return VirtualAlloc(0, size, MEM_RESERVE, PAGE_NOACCESS);
}

b32 sysCommitPages(void* memory, uptr size)
{
    return VirtualAlloc(memory, size, MEM_COMMIT, PAGE_READWRITE) != 0;
}

void sysFreePages(void* memory)
{
    VirtualFree(memory, 0, MEM_RELEASE);
}

#include "Memory.c"
#include "S3Fixture.c"

static b32 fakeCall(RcloneLibrary* rclone, const char* method, const char* input)
{
    RcloneRpcResult result = rclone->rpc((char*)method, (char*)input);
    b32 ok = result.status == 200;
    if (!ok)
    {
        printf("rclone %s failed: %s\n", method, result.output);
    }
    rclone->freeString(result.output);
    return ok;
}

int main(int argCount, char** args)
{
    char* end = 0;
    unsigned long port = argCount == 3 ? strtoul(args[2], &end, 10) : 0;
    if (port == 0 || port > 65535 || *end)
    {
        printf("Usage: s3-fake-server.exe <fixture> <port>\n");
        return 1;
    }
    FILE* fixture = fopen(args[1], "rb");
    if (!fixture)
    {
        printf("Can't open %s\n", args[1]);
        return 1;
    }

    HMODULE dll = LoadLibraryA("librclone.dll");
    RcloneLibrary rclone =
    {
        .initialize = dll ? (RcloneInitializeProc*)GetProcAddress(dll, "RcloneInitialize") : 0,
        .rpc = dll ? (RcloneRpcProc*)GetProcAddress(dll, "RcloneRPC") : 0,
        .freeString = dll ? (RcloneFreeStringProc*)GetProcAddress(dll, "RcloneFreeString") : 0,
    };
    if (!rclone.initialize || !rclone.rpc || !rclone.freeString)
    {
        printf("Can't load librclone.dll from next to the exe\n");
        return 1;
    }
    // NOTE: No config file: serving :memory: needs no remote, and the user's rclone.conf stays untouched.
    // rclone logs to stderr.
    if (!fakeCall(&rclone, "config/setpath", "{\"path\": \"\"}"))
    {
        return 1;
    }
    rclone.initialize();

    char start[160];
    snprintf(start, sizeof(start),
        "{\"type\": \"s3\", \"fs\": \":memory:\", \"addr\": \"127.0.0.1:%lu\", \"auth_key\": \"\", \"vfs_cache_mode\": \"off\"}", port);
    if (!fakeCall(&rclone, "serve/start", start))
    {
        return 1;
    }

    MemoryStack stack = mmStackReserve(Gigabytes(4));
    HINTERNET session = WinHttpOpen(L"s3-fake-server", WINHTTP_ACCESS_TYPE_NO_PROXY, 0, 0, 0);
    HINTERNET connection = session ? WinHttpConnect(session, L"127.0.0.1", (INTERNET_PORT)port, 0) : 0;
    if (!stack.memory || !connection)
    {
        printf("Can't connect to 127.0.0.1:%lu\n", port);
        return 1;
    }
    S3FixtureObject object;
    const char* error = 0;
    u32 count = 0;
    while (s3SeedNext(&stack, fixture, connection, &object, &error))
    {
        count += 1;
    }
    if (error)
    {
        printf("%s, line %u: %s\n", args[1], count + 1, error);
        return 1;
    }
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    fclose(fixture);

    printf("Serving %u objects from %s at http://127.0.0.1:%lu. Ctrl+C stops.\n", count, args[1], port);
    fflush(stdout);
    Sleep(INFINITE);
    return 0;
}
