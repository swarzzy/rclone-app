// Fills a running rclone serve s3 from a fixture file (format in README.md): one `<size> [name=value ...] <bucket/path>`
// line per object, or per count objects. Each object is that many zero bytes. Used by the tests and by s3-fake-server,
// which include this file.
// NOTE: The includer brings <windows.h>, <winhttp.h>, <stdio.h> and <stdlib.h> and links winhttp.lib. A testing tool,
// so it uses the CRT freely.

#include "S3Fixture.c"

static u32 s3Put(HINTERNET connection, const char* path, void* data, u32 size)
{
    // NOTE: Encode UTF-8 bytes as URL escapes before handing the path to WinHTTP.
    wchar_t url[3 * 512 + 2] = L"/";
    const wchar_t hex[] = L"0123456789ABCDEF";
    uptr urlLength = 1;
    for (const u8* byte = (const u8*)path; *byte; byte += 1)
    {
        u8 c = *byte;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '/' || c == '-' || c == '_' || c == '.' || c == '~')
        {
            url[urlLength] = c;
            urlLength += 1;
        }
        else
        {
            url[urlLength] = L'%';
            url[urlLength + 1] = hex[c >> 4];
            url[urlLength + 2] = hex[c & 15];
            urlLength += 3;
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

// Uploads the fixture's next object, reading the next line once the current one has no copies left. Returns 0 at the
// end of the file, or with *error set when a line is bad or an upload fails (object->lineNumber says where).
static b32 s3SeedNext(FILE* fixture, HINTERNET connection, S3FixtureObject* object, const char** error)
{
    if (!s3ReadObject(fixture, object, error))
    {
        return 0;
    }
    if (object->done == 1)
    {
        char* slash = strchr(object->name, '/');
        *slash = 0;
        u32 status = s3Put(connection, object->name, 0, 0);
        *slash = '/';
        // NOTE: Repeated bucket names are normal in the fixture.
        if (status != 200 && status != 409)
        {
            *error = "can't create a bucket";
            return 0;
        }
    }

    void* bytes = object->size ? calloc(1, object->size) : 0;
    b32 uploaded = (!object->size || bytes) && s3Put(connection, object->name, bytes, (u32)object->size) == 200;
    free(bytes);
    if (!uploaded)
    {
        *error = "can't upload an object";
        return 0;
    }
    return 1;
}
