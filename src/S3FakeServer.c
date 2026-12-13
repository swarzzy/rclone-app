// s3-fake-server: a local S3 server for trying the app without a real bucket. rclone's serve s3 over in-memory
// objects, filled from a fixture (see S3Fixture.c), anonymous, until the process is killed.
//
// Usage: s3-fake-server.exe <fixture> <port> [delayMs]
// The app reaches it through a remote in its rclone.conf, see README.md. With delayMs, rclone serves on port + 1 and a
// proxy on port waits delayMs before it forwards each chunk the client sends, so a test sees a slow listing.

#include "Base.h"
#include "Rclone.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>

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

// NOTE: One direction of a proxied connection. The client-to-server one also owns both sockets and closes them.
typedef struct FakeRelay
{
    SOCKET from;
    SOCKET to;
    DWORD delayMs;
    HANDLE back; // NOTE: The server-to-client relay's thread, waited for before closing.
} FakeRelay;

static DWORD WINAPI fakeRelay(void* param)
{
    FakeRelay* relay = param;
    char buffer[65536];
    b32 open = 1;
    while (open)
    {
        int size = recv(relay->from, buffer, sizeof(buffer), 0);
        open = size > 0;
        if (open && relay->delayMs)
        {
            Sleep(relay->delayMs);
        }
        for (int sent = 0; open && sent < size;)
        {
            int n = send(relay->to, buffer + sent, size - sent, 0);
            open = n > 0;
            sent += n;
        }
    }
    shutdown(relay->to, SD_SEND);
    if (relay->back)
    {
        WaitForSingleObject(relay->back, INFINITE);
        CloseHandle(relay->back);
        closesocket(relay->from);
        closesocket(relay->to);
    }
    free(relay);
    return 0;
}

// NOTE: Listens on port. Returns INVALID_SOCKET when it can't.
static SOCKET fakeListen(unsigned long port)
{
    struct sockaddr_in address =
    {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
        .sin_port = htons((u_short)port),
    };
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener != INVALID_SOCKET && (bind(listener, (struct sockaddr*)&address, sizeof(address)) || listen(listener, SOMAXCONN)))
    {
        closesocket(listener);
        listener = INVALID_SOCKET;
    }
    return listener;
}

// NOTE: Accepts forever, never returns; each connection gets a fresh one to servePort and two relay threads.
static void fakeProxy(SOCKET listener, unsigned long servePort, DWORD delayMs)
{
    struct sockaddr_in serveAddress =
    {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
        .sin_port = htons((u_short)servePort),
    };
    for (;;)
    {
        SOCKET client = accept(listener, 0, 0);
        if (client == INVALID_SOCKET)
        {
            continue;
        }
        SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (server == INVALID_SOCKET || connect(server, (struct sockaddr*)&serveAddress, sizeof(serveAddress)))
        {
            closesocket(server);
            closesocket(client);
            continue;
        }
        FakeRelay* back = calloc(1, sizeof(FakeRelay));
        FakeRelay* forth = calloc(1, sizeof(FakeRelay));
        back->from = server;
        back->to = client;
        forth->from = client;
        forth->to = server;
        forth->delayMs = delayMs;
        forth->back = CreateThread(0, 0, fakeRelay, back, 0, 0);
        CloseHandle(CreateThread(0, 0, fakeRelay, forth, 0, 0));
    }
}

int main(int argCount, char** args)
{
    char* end = 0;
    char* delayEnd = "";
    unsigned long port = argCount == 3 || argCount == 4 ? strtoul(args[2], &end, 10) : 0;
    unsigned long delayMs = argCount == 4 ? strtoul(args[3], &delayEnd, 10) : 0;
    unsigned long maxPort = delayMs ? 65534 : 65535;
    if (port == 0 || port > maxPort || *end || *delayEnd || delayMs > 60000)
    {
        printf("Usage: s3-fake-server.exe <fixture> <port> [delayMs]\n");
        return 1;
    }
    unsigned long servePort = delayMs ? port + 1 : port;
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
        "{\"type\": \"s3\", \"fs\": \":memory:\", \"addr\": \"127.0.0.1:%lu\", \"auth_key\": \"\", \"vfs_cache_mode\": \"off\"}", servePort);
    if (!fakeCall(&rclone, "serve/start", start))
    {
        return 1;
    }

    HINTERNET session = WinHttpOpen(L"s3-fake-server", WINHTTP_ACCESS_TYPE_NO_PROXY, 0, 0, 0);
    HINTERNET connection = session ? WinHttpConnect(session, L"127.0.0.1", (INTERNET_PORT)servePort, 0) : 0;
    if (!connection)
    {
        printf("Can't connect to 127.0.0.1:%lu\n", servePort);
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

    WSADATA wsa = {0};
    SOCKET listener = INVALID_SOCKET;
    if (delayMs)
    {
        listener = WSAStartup(MAKEWORD(2, 2), &wsa) ? INVALID_SOCKET : fakeListen(port);
        if (listener == INVALID_SOCKET)
        {
            printf("Can't listen on 127.0.0.1:%lu\n", port);
            return 1;
        }
    }
    printf("Serving %u objects from %s at http://127.0.0.1:%lu, %lu ms delay. Ctrl+C stops.\n", count, args[1], port, delayMs);
    fflush(stdout);
    if (delayMs)
    {
        fakeProxy(listener, servePort, delayMs);
    }
    else
    {
        Sleep(INFINITE);
    }
    return 0;
}
