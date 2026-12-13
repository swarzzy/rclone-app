// Fills a running rclone serve s3 from a fixture file: one `<size in bytes> <bucket/path>` line per object, UTF-8.
// Each object is that many zero bytes. Used by the tests and by s3-fake-server, which include this file.
// NOTE: The includer brings <windows.h>, <winhttp.h> and <stdio.h> and links winhttp.lib.

#include "Base.h"
#include "Memory.h"

typedef struct S3FixtureObject
{
    char line[512];
    Str8 path; // NOTE: bucket/path, in line.
    u64 size;
} S3FixtureObject;

static u32 s3Put(HINTERNET connection, const char* path, void* data, u32 size)
{
    // NOTE: Encode UTF-8 bytes as URL escapes before handing the path to WinHTTP.
    wchar_t url[3 * 512 + 2] = L"/";
    const wchar_t hex[] = L"0123456789ABCDEF";
    uptr at = 1;
    for (const u8* byte = (const u8*)path; *byte; byte += 1)
    {
        u8 c = *byte;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '/' || c == '-' || c == '_' || c == '.' || c == '~')
        {
            url[at++] = c;
        }
        else
        {
            url[at++] = L'%';
            url[at++] = hex[c >> 4];
            url[at++] = hex[c & 15];
        }
    }

    HINTERNET request = WinHttpOpenRequest(connection, L"PUT", url, 0, 0, 0, WINHTTP_FLAG_ESCAPE_DISABLE);
    DWORD status = 0;
    if (request)
    {
        DWORD statusSize = sizeof(status);
        if (WinHttpSendRequest(request, 0, 0, data, size, size, 0) && WinHttpReceiveResponse(request, 0))
        {
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        }
        WinHttpCloseHandle(request);
    }
    return status;
}

// Reads the fixture's next line and uploads its object, creating the bucket. Returns 0 at the end of the file, or
// with *error set when the line is bad or an upload fails. The object's bytes go on stack, which is rewound.
static b32 s3SeedNext(MemoryStack* stack, FILE* fixture, HINTERNET connection, S3FixtureObject* object, const char** error)
{
    char* line = object->line;
    if (!fgets(line, sizeof(object->line), fixture))
    {
        *error = ferror(fixture) ? "can't read the fixture" : 0;
        return 0;
    }
    char* end = 0;
    unsigned long long size = strtoull(line, &end, 10);
    // NOTE: WinHTTP sends at most 4 GB in one request.
    if (line[0] < '0' || line[0] > '9' || *end != ' ' || size > 0xffffffffull)
    {
        *error = "a line doesn't start with a size in bytes and a space";
        return 0;
    }
    char* path = end + 1;
    uptr length = strcspn(path, "\r\n");
    // NOTE: A line longer than the buffer would be read as two records.
    if (!path[length] && !feof(fixture))
    {
        *error = "a line is too long";
        return 0;
    }
    path[length] = 0;
    char* slash = strchr(path, '/');
    if (!slash || slash == path || !slash[1])
    {
        *error = "a path isn't bucket/path";
        return 0;
    }

    *slash = 0;
    u32 status = s3Put(connection, path, 0, 0);
    *slash = '/';
    // NOTE: Repeated bucket names are normal in the fixture.
    if (status != 200 && status != 409)
    {
        *error = "can't create a bucket";
        return 0;
    }

    MemoryStackMark mark = mmStackGetMark(stack);
    void* bytes = size ? mmStackPush(stack, size) : 0;
    if (bytes)
    {
        memset(bytes, 0, size);
    }
    b32 uploaded = (!size || bytes) && s3Put(connection, path, bytes, (u32)size) == 200;
    mmStackRewind(stack, mark);
    if (!uploaded)
    {
        *error = "can't upload an object";
        return 0;
    }
    object->path.data = (u8*)path;
    object->path.size = length;
    object->size = size;
    return 1;
}
