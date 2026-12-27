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
    b32 isSuccessful = result.status == HTTP_STATUS_OK;
    if (!isSuccessful)
    {
        printf("rclone %s failed: %s\n", method, result.output);
    }
    rclone->freeString(result.output);
    return isSuccessful;
}

#define FAKE_RELAY_BUFFER_SIZE 65536
#define FAKE_MAX_DELAY_MS 60000

static u32 g_RelayDelayMs;
static u32 g_ServePort;

typedef struct FakeRelay
{
    SOCKET from;
    SOCKET to;
    b32 isDelayed;
} FakeRelay;

// NOTE: Copies one direction until the sender closes, then passes the close on.
static DWORD WINAPI fakeCopyDirection(void* parameter)
{
    FakeRelay* relay = parameter;
    char buffer[FAKE_RELAY_BUFFER_SIZE];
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
                // NOTE: Unblocks the other direction's recv, so its thread ends too.
                shutdown(relay->from, SD_BOTH);
                shutdown(relay->to, SD_BOTH);
                return 0;
            }
            sentSize += size;
        }
    }

    shutdown(relay->to, SD_SEND);
    return 0;
}

// NOTE: One client connection: requests go to serve s3 delayed, replies come back at once.
static DWORD WINAPI fakeRunConnection(void* parameter)
{
    SOCKET client = (SOCKET)parameter;
    SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in address =
    {
        .sin_family = AF_INET,
        .sin_port = htons((u16)g_ServePort),
    };
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    b32 isConnected = server != INVALID_SOCKET && connect(server, (struct sockaddr*)&address, sizeof(address)) == 0;
    if (isConnected)
    {
        FakeRelay requests =
        {
            .from = client,
            .to = server,
            .isDelayed = 1,
        };
        FakeRelay replies =
        {
            .from = server,
            .to = client,
        };
        HANDLE replyThread = CreateThread(0, 0, fakeCopyDirection, &replies, 0, 0);
        if (replyThread)
        {
            fakeCopyDirection(&requests);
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

// NOTE: Returns INVALID_SOCKET when the port can't be listened on.
static SOCKET fakeListen(u32 port)
{
    WSADATA data = {0};
    b32 hasSockets = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    SOCKET listener = hasSockets ? socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) : INVALID_SOCKET;
    struct sockaddr_in address =
    {
        .sin_family = AF_INET,
        .sin_port = htons((u16)port),
    };
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (listener != INVALID_SOCKET)
    {
        b32 isListening = bind(listener, (struct sockaddr*)&address, sizeof(address)) == 0 &&
            listen(listener, SOMAXCONN) == 0;
        if (!isListening)
        {
            closesocket(listener);
            listener = INVALID_SOCKET;
        }
    }
    return listener;
}

// NOTE: Never returns.
static void fakeRunRelay(SOCKET listener)
{
    for (;;)
    {
        SOCKET client = accept(listener, 0, 0);
        if (client == INVALID_SOCKET)
        {
            continue;
        }
        HANDLE thread = CreateThread(0, 0, fakeRunConnection, (void*)client, 0, 0);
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
    unsigned long portArgument = argCount == 3 || argCount == 4 ? strtoul(args[2], &end, 10) : 0;
    b32 isValid = portArgument != 0 && portArgument <= UINT16_MAX && !*end;
    u32 port = (u32)portArgument;
    if (isValid && argCount == 4)
    {
        // NOTE: At most a minute: strtoul wraps a negative value into a huge one.
        unsigned long delayArgument = strtoul(args[3], &end, 10);
        isValid = !*end && args[3][0] >= '0' && args[3][0] <= '9' && delayArgument <= FAKE_MAX_DELAY_MS;
        g_RelayDelayMs = (u32)delayArgument;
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
    b32 isPathSet = fakeCall(&rclone, "config/setpath", "{\"path\": \"\"}");
    if (!isPathSet)
    {
        return 1;
    }
    rclone.initialize();

    // NOTE: With a delay, serve s3 takes any free port and the relay takes the asked one.
    g_ServePort = g_RelayDelayMs ? 0 : port;
    char start[160];
    snprintf(start, sizeof(start),
        "{\"type\": \"s3\", \"fs\": \":memory:\", \"addr\": \"127.0.0.1:%u\", \"auth_key\": \"\", \"vfs_cache_mode\": \"off\"}",
        g_ServePort);
    RcloneRpcResult started = rclone.rpc("serve/start", start);
    const char* addressText = started.output ? strstr(started.output, "\"addr\": \"127.0.0.1:") : 0;
    b32 isServing = started.status == HTTP_STATUS_OK && addressText &&
        sscanf(addressText, "\"addr\": \"127.0.0.1:%u", &g_ServePort) == 1;
    if (!isServing)
    {
        printf("rclone serve/start failed: %s\n", started.output);
        return 1;
    }
    rclone.freeString(started.output);

    HINTERNET session = WinHttpOpen(L"s3-fake-server", WINHTTP_ACCESS_TYPE_NO_PROXY, 0, 0, 0);
    HINTERNET connection = session ? WinHttpConnect(session, L"127.0.0.1", (INTERNET_PORT)g_ServePort, 0) : 0;
    if (!connection)
    {
        printf("Can't connect to 127.0.0.1:%u\n", g_ServePort);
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

    // NOTE: Listens before saying Serving, so whoever waits for it can connect at once.
    SOCKET listener = g_RelayDelayMs ? fakeListen(port) : INVALID_SOCKET;
    if (g_RelayDelayMs && listener == INVALID_SOCKET)
    {
        printf("Can't listen on 127.0.0.1:%u\n", port);
        return 1;
    }

    printf("Serving %u objects from %s at http://127.0.0.1:%u, %u ms delay. Ctrl+C stops.\n", count, args[1], port,
        g_RelayDelayMs);
    fflush(stdout);
    if (g_RelayDelayMs)
    {
        fakeRunRelay(listener);
    }
    Sleep(INFINITE);
    return 0;
}
