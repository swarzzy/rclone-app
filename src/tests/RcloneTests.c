// librclone.dll from librclone/, copied next to the tests exe by the build. testContains is in UiTests.c.

#include <winhttp.h>

static Str8 testExeDirectory(MemoryStack* stack)
{
    char path[MAX_PATH];
    DWORD length = GetModuleFileNameA(NULL, path, ArrayCount(path));
    while (length > 0 && path[length - 1] != '\\')
    {
        length -= 1;
    }
    Str8 result =
    {
        .data = mmStackPush(stack, length),
        .size = length,
    };
    memcpy(result.data, path, length);
    return result;
}

// NOTE: How the path shows up in rclone's JSON: backslashes doubled, in quotes.
static const char* testJsonPath(MemoryStack* stack, Str8 directory, const char* file)
{
    char* result = mmStackPush(stack, 2 * directory.size + strlen(file) + 3);
    char* at = result;
    *at++ = '"';
    for (uptr i = 0; i < directory.size; i += 1)
    {
        if (directory.data[i] == '\\')
        {
            *at++ = '\\';
        }
        *at++ = (char)directory.data[i];
    }
    strcpy(at, file);
    strcat(at, "\"");
    return result;
}

static RcloneListJob testParseList(MemoryStack* stack, const char* reply, b32* ok)
{
    RcloneListJob job = {0};
    b32 success = 0;
    Str8 text =
    {
        .data = (u8*)reply,
        .size = strlen(reply),
    };
    *ok = rcParseListReply(stack, text, &job, &success);
    return job;
}

Test(RcloneParseListReply)
{
    MemoryStack stack = mmStackReserve(Megabytes(1));
    b32 ok = 0;
    RcloneListJob job = testParseList(&stack, "{\"executeId\": \"x\", \"jobid\": 7}\n", &ok);
    Expect(ok);
    ExpectEq(job.id, 7);
    Expect(!job.finished);

    // NOTE: Keys in any order, fields we don't use (nested too) skipped. Go escapes & as \u0026.
    const char* status =
        "{\"duration\": 0.02, \"error\": \"\", \"finished\": true, \"id\": 7, \"output\": {\"list\": ["
        "{\"IsDir\": false, \"ModTime\": \"\", \"Path\": \"bucket/a \\\"q\\\" \\\\ \\u0026 \\u00fc \\ud83d\\ude00\", \"Size\": 5368709120, \"x\": [1, {\"y\": null}]},"
        "{\"Size\": 0, \"Path\": \"b\\/c.txt \xC3\xBC \\ud800!\\udfff\"}"
        "]}, \"success\": true, \"startTime\": \"t\"}";
    job = testParseList(&stack, status, &ok);
    Expect(ok);
    Expect(job.finished);
    ExpectEq(job.error.size, 0);
    Require(job.fileCount == 2);
    Expect(str32Equals(job.files[0].path, Str32Lit("bucket/a \"q\" \\ & \u00fc \U0001F600")));
    ExpectEq(job.files[0].size, 5368709120ll);
    Expect(str32Equals(job.files[1].path, Str32Lit("b/c.txt \u00fc \ufffd!\ufffd")));
    ExpectEq(job.files[1].size, 0);

    job = testParseList(&stack, "{\"error\": \"didn't find section in config file (\\\"s3\\\")\", \"finished\": true, \"output\": {}, \"success\": false}", &ok);
    Expect(ok);
    Expect(str32Equals(job.error, Str32Lit("didn't find section in config file (\"s3\")")));
    ExpectEq(job.fileCount, 0);

    job = testParseList(&stack, "{\"finished\": true, \"output\": {\"list\": []}, \"success\": true}", &ok);
    Expect(ok);
    ExpectEq(job.fileCount, 0);

    // NOTE: Cut short, a bad escape, trailing junk, not an object.
    testParseList(&stack, "{\"finished\": true, \"output\": {\"list\": [{\"Path\": \"a", &ok);
    Expect(!ok);
    testParseList(&stack, "{\"error\": \"\\x\"}", &ok);
    Expect(!ok);
    testParseList(&stack, "{\"jobid\": 1} x", &ok);
    Expect(!ok);
    testParseList(&stack, "", &ok);
    Expect(!ok);
    sysFreePages(stack.memory);
}

static RcloneFile* testFindFile(RcloneListJob* job, Str32 path)
{
    for (u32 i = 0; i < job->fileCount; i += 1)
    {
        if (str32Equals(job->files[i].path, path))
        {
            return &job->files[i];
        }
    }
    return 0;
}

static u32 testPutS3(HINTERNET connection, const char* path, void* data, u32 size)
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

static u32 testSeedS3(MemoryStack* stack, FILE* fixture, HINTERNET connection, RcloneFile* files, u32 capacity)
{
    char line[512];
    u32 count = 0;
    while (fgets(line, sizeof(line), fixture))
    {
        char* end = 0;
        unsigned long size = strtoul(line, &end, 10);
        if (!Expect(line[0] >= '0' && line[0] <= '9' && *end == ' ') || !Expect(count < capacity))
        {
            return 0;
        }
        char* path = end + 1;
        uptr length = strcspn(path, "\r\n");
        // NOTE: A line longer than the buffer would be read as two records.
        if (!Expect(path[length] || feof(fixture)))
        {
            return 0;
        }
        path[length] = 0;
        char* slash = strchr(path, '/');
        if (!Expect(slash && slash != path && slash[1]))
        {
            return 0;
        }

        *slash = 0;
        u32 status = testPutS3(connection, path, 0, 0);
        *slash = '/';
        // NOTE: Repeated bucket names are normal in the fixture.
        if (!Expect(status == 200 || status == 409))
        {
            return 0;
        }

        Str8 name =
        {
            .data = (u8*)path,
            .size = strlen(path),
        };
        files[count].path = utf8ToStr32(stack, name);
        files[count].size = size;

        MemoryStackMark mark = mmStackGetMark(stack);
        void* bytes = size ? mmStackPush(stack, size) : 0;
        if (bytes)
        {
            memset(bytes, 0, size);
        }
        b32 uploaded = Expect(!size || bytes) && ExpectEq(testPutS3(connection, path, bytes, size), 200);
        mmStackRewind(stack, mark);
        if (!uploaded)
        {
            return 0;
        }
        count += 1;
    }
    return Expect(!ferror(fixture)) ? count : 0;
}

static void testListS3(MemoryStack* stack, MemoryStack* scratch, FILE* fixture, u32 port)
{
    HINTERNET session = WinHttpOpen(L"rclone-app tests", WINHTTP_ACCESS_TYPE_NO_PROXY, 0, 0, 0);
    Require(session);
    WinHttpSetTimeouts(session, 1000, 1000, 1000, 1000);
    HINTERNET connection = WinHttpConnect(session, L"127.0.0.1", (INTERNET_PORT)port, 0);
    RcloneFile expected[16] = {0};
    u32 count = 0;
    if (Expect(connection))
    {
        count = testSeedS3(stack, fixture, connection, expected, ArrayCount(expected));
        WinHttpCloseHandle(connection);
    }
    WinHttpCloseHandle(session);
    Require(count);

    char remote[160];
    i32 length = stbsp_snprintf(remote, sizeof(remote),
        ":s3,provider=Other,env_auth=false,access_key_id=,secret_access_key=,endpoint='http://127.0.0.1:%u':", port);
    Str8 fs =
    {
        .data = (u8*)remote,
        .size = (uptr)length,
    };
    RcloneListJob job = {0};
    rcListStart(scratch, stack, fs, &job);
    Expect(job.id > 0);
    for (u32 i = 0; i < 500 && !job.finished; i += 1)
    {
        Sleep(10);
        rcListPoll(scratch, stack, &job);
    }
    Expect(job.finished);
    ExpectEq(job.error.size, 0);
    ExpectEq(job.fileCount, count);
    for (u32 i = 0; i < count; i += 1)
    {
        RcloneFile* file = testFindFile(&job, expected[i].path);
        Expect(file && file->size == expected[i].size);
    }
}

// NOTE: rclone starts once per process and can't stop, so all librclone checks are one test.
Test(RcloneInit)
{
    MemoryStack stack = mmStackReserve(Megabytes(16));
    Str8 exeDirectory = testExeDirectory(&stack);
    Str8 notStarted = {0};
    ExpectEq(rcCall(&stack, "core/version", "", &notStarted), 0);
    Expect(testContains(notStarted, "\"error\": \"rclone didn't start"));
    HMODULE dll = LoadLibraryA("librclone.dll");
    Require(dll);
    RcloneLibrary library =
    {
        .initialize = (RcloneInitializeProc*)GetProcAddress(dll, "RcloneInitialize"),
        .rpc = (RcloneRpcProc*)GetProcAddress(dll, "RcloneRPC"),
        .freeString = (RcloneFreeStringProc*)GetProcAddress(dll, "RcloneFreeString"),
    };
    Require(library.initialize && library.rpc && library.freeString);
    Require(rcInit(&stack, &library, exeDirectory));

    Str8 output = {0};
    ExpectEq(rcCall(&stack, "core/version", "", &output), 200);
    // NOTE: The version go.mod pins, with no "-DEV": BuildRclone.cs sets it.
    Expect(testContains(output, "\"version\": \"v1.76.1\""));

    // NOTE: Our own config next to the exe, never the user's rclone.conf. JSON escapes the backslashes.
    ExpectEq(rcCall(&stack, "config/paths", "", &output), 200);
    Expect(testContains(output, testJsonPath(&stack, exeDirectory, "rclone.conf")));

    ExpectEq(rcCall(&stack, "options/get", "{\"blocks\": \"log\"}", &output), 200);
    Expect(testContains(output, testJsonPath(&stack, exeDirectory, "rclone.log")));

    ExpectEq(rcCall(&stack, "no/such/call", "", &output), 404);

    char fixturePath[MAX_PATH];
    stbsp_snprintf(fixturePath, sizeof(fixturePath), "%.*sS3Fixture.txt", (int)exeDirectory.size, (char*)exeDirectory.data);
    FILE* fixture = fopen(fixturePath, "rb");
    Require(fixture);

    MemoryStack scratch = mmStackReserve(Megabytes(16));
    const char* start = "{\"type\":\"s3\",\"fs\":\":memory:\",\"addr\":\"127.0.0.1:0\",\"auth_key\":\"\",\"vfs_cache_mode\":\"off\"}";
    if (ExpectEq(rcCall(&stack, "serve/start", start, &output), 200))
    {
        JsonReader json =
        {
            .at = output.data,
            .end = output.data + output.size,
        };
        Str8 id = {0};
        Str8 addr = {0};
        Str8 key = {0};
        while (jsonNextMember(&json, &key))
        {
            if (jsonKeyIs(key, "id"))
            {
                id = utf8FromStr32(&stack, jsonString(&stack, &json));
            }
            else if (jsonKeyIs(key, "addr"))
            {
                addr = utf8FromStr32(&stack, jsonString(&stack, &json));
            }
            else
            {
                jsonSkipValue(&json);
            }
        }

        u32 port = 0;
        char address[32];
        stbsp_snprintf(address, sizeof(address), "%.*s", (int)addr.size, (char*)addr.data);
        if (Expect(!json.failed && sscanf_s(address, "127.0.0.1:%u", &port) == 1 && port > 0 && port <= 65535))
        {
            testListS3(&stack, &scratch, fixture, port);
        }

        if (Expect(id.size && id.size < 32))
        {
            char stop[48];
            stbsp_snprintf(stop, sizeof(stop), "{\"id\":\"%.*s\"}", (int)id.size, (char*)id.data);
            ExpectEq(rcCall(&stack, "serve/stop", stop, &output), 200);
        }
    }
    fclose(fixture);

    RcloneListJob job = {0};
    rcListStart(&scratch, &stack, Str8Lit("nosuchremote:"), &job);
    for (u32 i = 0; i < 500 && !job.finished; i += 1)
    {
        Sleep(10);
        rcListPoll(&scratch, &stack, &job);
    }
    Expect(job.finished && str32Equals(job.error, Str32Lit("didn't find section in config file (\"nosuchremote\")")));
    ExpectEq(scratch.used, 0);
    sysFreePages(scratch.memory);
    sysFreePages(stack.memory);
}
