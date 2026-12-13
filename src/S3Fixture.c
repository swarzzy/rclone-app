// Fills a running rclone serve s3 from a fixture file (format in README.md): one `<size> [name=value ...] <bucket/path>`
// line per object, or per count objects. Each object is that many zero bytes. Used by the tests and by s3-fake-server,
// which include this file.
// NOTE: The includer brings <windows.h>, <winhttp.h>, <stdio.h> and <stdlib.h> and links winhttp.lib. A testing tool,
// so it uses the CRT freely.

#include "Base.h"

#define S3_FIXTURE_MAX_COUNT 1000000

// NOTE: Zeroed before the first s3SeedNext. Keeps the current line between calls, for its count objects.
typedef struct S3FixtureObject
{
    char line[512];
    char* pattern; // NOTE: bucket/path in line, {n} for the copy number.
    u64 size;
    u32 count;
    u32 done;
    u32 lineNumber;
    char name[512];
    Str8 path; // NOTE: The last uploaded object's bucket/path, in name.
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

// Reads and checks the fixture's next line into object, and creates its bucket. Returns 0 at the end of the file, or
// with *error set.
static b32 s3ReadLine(FILE* fixture, HINTERNET connection, S3FixtureObject* object, const char** error)
{
    char* line = object->line;
    if (!fgets(line, sizeof(object->line), fixture))
    {
        *error = ferror(fixture) ? "can't read the fixture" : 0;
        return 0;
    }
    object->lineNumber += 1;
    char* end = 0;
    unsigned long long size = strtoull(line, &end, 10);
    // NOTE: WinHTTP sends at most 4 GB in one request.
    if (line[0] < '0' || line[0] > '9' || *end != ' ' || size > 0xffffffffull)
    {
        *error = "a line doesn't start with a size in bytes and a space";
        return 0;
    }
    char* at = end + 1;
    uptr length = strcspn(at, "\r\n");
    // NOTE: A line longer than the buffer would be read as two records.
    if (!at[length] && !feof(fixture))
    {
        *error = "a line is too long";
        return 0;
    }
    at[length] = 0;

    // NOTE: name=value fields until the path. A bucket name can't hold '=', so a field is a word with '=' before any '/'.
    object->count = 1;
    for (;;)
    {
        uptr wordLength = strcspn(at, " ");
        uptr nameLength = strcspn(at, "=/ ");
        if (at[nameLength] != '=')
        {
            break;
        }
        if (nameLength == 5 && memcmp(at, "count", 5) == 0)
        {
            char* value = at + 6;
            unsigned long count = strtoul(value, &end, 10);
            if (value[0] < '1' || value[0] > '9' || end != at + wordLength || count > S3_FIXTURE_MAX_COUNT)
            {
                *error = "count isn't a number from 1 to 1000000";
                return 0;
            }
            object->count = count;
        }
        else
        {
            *error = "unknown name=value field";
            return 0;
        }
        if (at[wordLength] != ' ')
        {
            *error = "a line has no path";
            return 0;
        }
        at += wordLength + 1;
    }

    char* slash = strchr(at, '/');
    if (!slash || slash == at || !slash[1])
    {
        *error = "a path isn't bucket/path";
        return 0;
    }
    char* number = strstr(at, "{n}");
    b32 numberMissing = object->count > 1 && !number;
    if (numberMissing || (number && number < slash))
    {
        *error = "count needs {n} in the path, after the bucket";
        return 0;
    }

    *slash = 0;
    u32 status = s3Put(connection, at, 0, 0);
    *slash = '/';
    // NOTE: Repeated bucket names are normal in the fixture.
    if (status != 200 && status != 409)
    {
        *error = "can't create a bucket";
        return 0;
    }
    object->pattern = at;
    object->size = size;
    object->done = 0;
    return 1;
}

// Uploads the fixture's next object, reading the next line once the current one has no copies left. Returns 0 at the
// end of the file, or with *error set when a line is bad or an upload fails (object->lineNumber says where).
static b32 s3SeedNext(FILE* fixture, HINTERNET connection, S3FixtureObject* object, const char** error)
{
    if (object->done == object->count && !s3ReadLine(fixture, connection, object, error))
    {
        return 0;
    }

    // NOTE: Every {n} becomes the copy number, from 1.
    char number[16];
    uptr numberLength = (uptr)snprintf(number, sizeof(number), "%u", object->done + 1);
    uptr length = 0;
    for (char* at = object->pattern; *at; at += 1)
    {
        b32 isNumber = at[0] == '{' && at[1] == 'n' && at[2] == '}';
        uptr partLength = isNumber ? numberLength : 1;
        if (length + partLength >= sizeof(object->name))
        {
            *error = "a path is too long";
            return 0;
        }
        memcpy(object->name + length, isNumber ? number : at, partLength);
        length += partLength;
        if (isNumber)
        {
            at += 2;
        }
    }
    object->name[length] = 0;

    void* bytes = object->size ? calloc(1, object->size) : 0;
    b32 uploaded = (!object->size || bytes) && s3Put(connection, object->name, bytes, (u32)object->size) == 200;
    free(bytes);
    if (!uploaded)
    {
        *error = "can't upload an object";
        return 0;
    }
    object->path.data = (u8*)object->name;
    object->path.size = length;
    object->done += 1;
    return 1;
}
