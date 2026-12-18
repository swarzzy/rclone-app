// s3-fake-server: a local S3 server for trying the app without a real bucket. rclone's serve s3 over in-memory
// objects, filled from a fixture (see S3Fixture.c), anonymous, until the process is killed.
//
// Usage: s3-fake-server.exe <fixture> <port> [delayMs]
// The app reaches it through a remote with endpoint http://127.0.0.1:<port>, see README.md. With delayMs, a relay in
// front of serve s3 holds each piece of a request that long, so a listing stays "Loading..." for a while.

#include "Base.h"
#include "Rclone.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>

#include "S3Seed.c"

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

static DWORD g_RelayDelayMs;
static unsigned long g_ServePort;

typedef struct FakeRelay
{
    SOCKET from;
    SOCKET to;
    b32 isDelayed;
} FakeRelay;

// NOTE: Copies one direction until the sender closes, then passes the close on.
static DWORD WINAPI fakeRelay(void* parameter)
{
    FakeRelay* relay = parameter;
    char buffer[65536];
    int receivedSize = 0;
    while ((receivedSize = recv(relay->from, buffer, sizeof(buffer), 0)) > 0)
    {
        if (relay->isDelayed)
        {
            Sleep(g_RelayDelayMs);
        }
        int sentSize = 0;
        while (sentSize < receivedSize)
        {
            int size = send(relay->to, buffer + sentSize, receivedSize - sentSize, 0);
            if (size <= 0)
            {
                return 0;
            }
            sentSize += size;
        }
    }
    shutdown(relay->to, SD_SEND);
    return 0;
}

// NOTE: One client connection: requests go to serve s3 delayed, replies come back at once.
static DWORD WINAPI fakeRelayConnection(void* parameter)
{
    SOCKET client = (SOCKET)parameter;
    SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((u16)g_ServePort)};
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (server != INVALID_SOCKET && connect(server, (struct sockaddr*)&address, sizeof(address)) == 0)
    {
        FakeRelay requests = {.from = client, .to = server, .isDelayed = 1};
        FakeRelay replies = {.from = server, .to = client};
        HANDLE replyThread = CreateThread(0, 0, fakeRelay, &replies, 0, 0);
        if (replyThread)
        {
            fakeRelay(&requests);
            WaitForSingleObject(replyThread, INFINITE);
            CloseHandle(replyThread);
        }
    }
    if (server != INVALID_SOCKET)
    {
        closesocket(server);
    }
    closesocket(client);
    return 0;
}

static void fakeRunRelay(unsigned long port)
{
    WSADATA data;
    SOCKET listener = WSAStartup(MAKEWORD(2, 2), &data) == 0 ? socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) : INVALID_SOCKET;
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((u16)port)};
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (listener == INVALID_SOCKET || bind(listener, (struct sockaddr*)&address, sizeof(address)) != 0 ||
        listen(listener, SOMAXCONN) != 0)
    {
        printf("Can't listen on 127.0.0.1:%lu\n", port);
        return;
    }
    for (;;)
    {
        SOCKET client = accept(listener, 0, 0);
        if (client == INVALID_SOCKET)
        {
            continue;
        }
        HANDLE thread = CreateThread(0, 0, fakeRelayConnection, (void*)client, 0, 0);
        if (thread)
        {
            CloseHandle(thread);
        }
        else
        {
            closesocket(client);
        }
    }
}

int main(int argCount, char** args)
{
    char* end = 0;
    unsigned long port = argCount == 3 || argCount == 4 ? strtoul(args[2], &end, 10) : 0;
    b32 isValid = port != 0 && port <= 65535 && !*end;
    if (isValid && argCount == 4)
    {
        g_RelayDelayMs = strtoul(args[3], &end, 10);
        isValid = !*end && args[3][0];
    }
    if (!isValid)
    {
        printf("Usage: s3-fake-server.exe <fixture> <port> [delayMs]\n");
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

    // NOTE: With a delay, serve s3 takes any free port and the relay takes the asked one.
    g_ServePort = g_RelayDelayMs ? 0 : port;
    char start[160];
    snprintf(start, sizeof(start),
        "{\"type\": \"s3\", \"fs\": \":memory:\", \"addr\": \"127.0.0.1:%lu\", \"auth_key\": \"\", \"vfs_cache_mode\": \"off\"}",
        g_ServePort);
    RcloneRpcResult started = rclone.rpc("serve/start", start);
    const char* addressText = started.output ? strstr(started.output, "\"addr\": \"127.0.0.1:") : 0;
    if (started.status != 200 || !addressText || sscanf(addressText, "\"addr\": \"127.0.0.1:%lu", &g_ServePort) != 1)
    {
        printf("rclone serve/start failed: %s\n", started.output);
        return 1;
    }
    rclone.freeString(started.output);

    HINTERNET session = WinHttpOpen(L"s3-fake-server", WINHTTP_ACCESS_TYPE_NO_PROXY, 0, 0, 0);
    HINTERNET connection = session ? WinHttpConnect(session, L"127.0.0.1", (INTERNET_PORT)g_ServePort, 0) : 0;
    if (!connection)
    {
        printf("Can't connect to 127.0.0.1:%lu\n", g_ServePort);
        return 1;
    }
    S3FixtureObject object = {0};
    const char* error = 0;
    u32 count = 0;
    while (s3SeedNext(fixture, connection, &object, &error))
    {
        count += 1;
    }
    if (error)
    {
        printf("%s, line %u: %s\n", args[1], object.lineNumber, error);
        return 1;
    }
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    fclose(fixture);

    printf("Serving %u objects from %s at http://127.0.0.1:%lu, %lu ms delay. Ctrl+C stops.\n", count, args[1], port,
        g_RelayDelayMs);
    fflush(stdout);
    if (g_RelayDelayMs)
    {
        fakeRunRelay(port);
        return 1;
    }
    Sleep(INFINITE);
    return 0;
}
