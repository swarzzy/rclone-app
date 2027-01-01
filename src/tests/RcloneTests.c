// librclone.dll from librclone/, copied next to the tests exe by the build. testContains is in UiTests.c.

#include <winhttp.h>

#include "S3Seed.c"

// NOTE: How the path shows up in rclone's JSON: backslashes doubled, in quotes.
static const char* testBuildJsonPath(MemoryStack* stack, Str8 directory, const char* file)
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

static RcloneListJob testParseList(MemoryStack* stack, const char* reply, b32* isParsed)
{
    RcloneListJob job = {0};
    b32 isSuccessful = 0;
    Str8 text =
    {
        .data = (u8*)reply,
        .size = strlen(reply),
    };
    *isParsed = rcParseJobReply(stack, text, &job, &isSuccessful);
    return job;
}

// NOTE: Expected values from Python's calendar.timegm.
Test(RcloneParsesTime)
{
    ExpectEq(rcParseTime(Str32Lit("1970-01-01T00:00:00Z")), 0);
    ExpectEq(rcParseTime(Str32Lit("1969-12-31T23:59:59Z")), -1);
    ExpectEq(rcParseTime(Str32Lit("2024-02-29T12:00:00.5Z")), 1709208000);
    ExpectEq(rcParseTime(Str32Lit("2000-03-01T00:00:00Z")), 951868800);
    ExpectEq(rcParseTime(Str32Lit("2100-03-01T00:00:00Z")), 4107542400);
    ExpectEq(rcParseTime(Str32Lit("2026-12-01T10:14:05.123456789Z")), 1796120045);
    ExpectEq(rcParseTime(Str32Lit("2026-12-01T10:14:05")), 1796120045);

    // NOTE: Not that shape: 0.
    ExpectEq(rcParseTime(Str32Lit("")), 0);
    ExpectEq(rcParseTime(Str32Lit("2026-12-01T10:14")), 0);
    ExpectEq(rcParseTime(Str32Lit("2026-12-01 10:14:05Z")), 0);
    ExpectEq(rcParseTime(Str32Lit("2026-1-01T10:14:05Z")), 0);
}

Test(RcloneParsesExactTime)
{
    ExpectEq(rcParseExactTime(Str32Lit("1970-01-01T00:00:01Z")), 10000000);
    ExpectEq(rcParseExactTime(Str32Lit("2023-11-14T22:13:20.1234567Z")), 17000000001234567);
    ExpectEq(rcParseExactTime(Str32Lit("2023-11-14T14:13:20.1234567-08:00")), 17000000001234567);
    ExpectEq(rcParseExactTime(Str32Lit("2023-11-15T03:43:20.12+05:30")), 17000000001200000);
    // NOTE: 100 ns is the finest a local file has.
    ExpectEq(rcParseExactTime(Str32Lit("2023-11-14T22:13:20.123456789Z")), 17000000001234567);
    ExpectEq(rcParseExactTime(Str32Lit("")), 0);
}

Test(RcloneParseListReply)
{
    MemoryStack stack = mmStackReserve(Megabytes(1));
    b32 isParsed = 0;
    RcloneListJob job = testParseList(&stack, "{\"executeId\": \"x\", \"jobid\": 7}\n", &isParsed);
    Expect(isParsed);
    ExpectEq(job.id, 7);
    Expect(!job.isFinished);

    // NOTE: Keys in any order, fields we don't use (nested too) skipped. Go escapes & as \u0026.
    const char* status =
        "{\"duration\": 0.02, \"error\": \"\", \"finished\": true, \"id\": 7, \"output\": {\"list\": ["
        "{\"IsDir\": false, \"ModTime\": \"\", \"Path\": \"bucket/a \\\"q\\\" \\\\ \\u0026 \\u00fc \\ud83d\\ude00\", \"Size\": 5368709120, \"x\": [1, {\"y\": null}]},"
        "{\"Size\": 0, \"Path\": \"b\\/c.txt \xC3\xBC \\ufffd!\\ufffd\"}"
        "]}, \"success\": true, \"startTime\": \"t\"}";
    job = testParseList(&stack, status, &isParsed);
    Expect(isParsed);
    Expect(job.isFinished);
    ExpectEq(job.error.size, 0);
    Require(job.fileCount == 2);
    Expect(str32Equals(job.files[0].path, Str32Lit("bucket/a \"q\" \\ & \u00fc \U0001F600")));
    ExpectEq(job.files[0].size, 5368709120ll);
    Expect(str32Equals(job.files[1].path, Str32Lit("b/c.txt \u00fc \ufffd!\ufffd")));
    ExpectEq(job.files[1].size, 0);

    job = testParseList(&stack, "{\"error\": \"didn't find section in config file (\\\"s3\\\")\", \"finished\": true, \"output\": {}, \"success\": false}", &isParsed);
    Expect(isParsed);
    Expect(str32Equals(job.error, Str32Lit("didn't find section in config file (\"s3\")")));
    ExpectEq(job.fileCount, 0);

    job = testParseList(&stack, "{\"finished\": true, \"output\": {\"list\": []}, \"success\": true}", &isParsed);
    Expect(isParsed);
    ExpectEq(job.fileCount, 0);

    // NOTE: Cut short, a bad escape, trailing junk, not an object.
    testParseList(&stack, "{\"finished\": true, \"output\": {\"list\": [{\"Path\": \"a", &isParsed);
    Expect(!isParsed);
    testParseList(&stack, "{\"error\": \"\\x\"}", &isParsed);
    Expect(!isParsed);
    testParseList(&stack, "{\"jobid\": 1} x", &isParsed);
    Expect(!isParsed);
    testParseList(&stack, "", &isParsed);
    Expect(!isParsed);

    // NOTE: A malformed field after a complete listing must discard the partial result and its storage.
    uptr used = stack.used;
    Str8 broken = Str8Lit("{\"finished\":true,\"success\":true,\"output\":{\"list\":[{\"Path\":\"a\"}]},"
                          "\"extra\":\"\\ud800xudc00\"}");
    RcloneListJob rejected = {0};
    rcTakeListReply(&stack, RC_STATUS_OK, broken, &rejected);
    Expect(rejected.isFinished && !rejected.files && !rejected.fileCount);
    Expect(str32Equals(rejected.error, Str32Lit("rclone: can't read its reply")));
    ExpectEq(stack.used, used);
    sysFreePages(stack.memory);
}

// NOTE: How rclone lists the S3 keys "bucket/a//x.txt" and "bucket//x.txt": one level, then recursive.
Test(RcloneRefusesEmptyFolderNames)
{
    static const char* const PATHS[] = {"bucket/a/", "bucket//", "bucket/a//x.txt", "bucket//x.txt", "/x.txt"};
    const u32 folderPathCount = 2; // NOTE: The first ones in PATHS are folders.
    MemoryStack stack = mmStackReserve(Megabytes(1));
    for (u32 i = 0; i < ArrayCount(PATHS); i += 1)
    {
        const char* isDirJsonValue = i < folderPathCount ? "true" : "false";
        char text[256];
        i32 length = stbsp_snprintf(text, sizeof(text), "{\"finished\": true, \"success\": true, \"output\": {\"list\": ["
            "{\"Path\": \"bucket/b.txt\"}, {\"Path\": \"%s\", \"IsDir\": %s}]}}", PATHS[i], isDirJsonValue);
        Str8 reply =
        {
            .data = (u8*)text,
            .size = (uptr)length,
        };
        RcloneListJob job = {0};
        rcTakeListReply(&stack, RC_STATUS_OK, reply, &job);

        length = stbsp_snprintf(text, sizeof(text),
            "S3 has a key with an empty folder name, which the app doesn't support: \"%s\"", PATHS[i]);
        Str8 expected =
        {
            .data = (u8*)text,
            .size = (uptr)length,
        };
        Str32 expectedError = utf8ToStr32(&stack, expected);
        Expect(job.isFinished && !job.files && !job.fileCount);
        Expect(str32Equals(job.error, expectedError));
    }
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

static u32 testSeedS3(MemoryStack* stack, FILE* fixture, HINTERNET connection, RcloneFile* files, u32 capacity)
{
    S3FixtureObject object = {0};
    const char* error = 0;
    u32 objectCount = 0;
    while (s3SeedNext(fixture, connection, &object, &error))
    {
        if (!Expect(objectCount < capacity))
        {
            return 0;
        }
        files[objectCount].path = utf8ToStr32(stack, object.path);
        files[objectCount].size = (i64)object.size;
        objectCount += 1;
    }
    return Expect(!error) ? objectCount : 0;
}

static const char* testGetFixtureError(const char* text)
{
    FILE* file = tmpfile();
    if (!Expect(file))
    {
        return "";
    }
    fputs(text, file);
    rewind(file);
    S3FixtureObject object = {0};
    const char* error = 0;
    // NOTE: Every line here fails before any upload, so no connection.
    b32 isSeeded = s3SeedNext(file, 0, &object, &error);
    fclose(file);
    Expect(!isSeeded && object.lineNumber == 1);
    return error ? error : "";
}

Test(S3FixtureBadLines)
{
    Expect(!strcmp(testGetFixtureError("x a/b\n"), "a line doesn't start with a size in bytes and a space"));
    Expect(!strcmp(testGetFixtureError("5 count=0 a/{n}\n"), "count isn't a number from 1 to 1000000"));
    Expect(!strcmp(testGetFixtureError("5 count=1000001 a/{n}\n"), "count isn't a number from 1 to 1000000"));
    Expect(!strcmp(testGetFixtureError("5 count=2x a/{n}\n"), "count isn't a number from 1 to 1000000"));
    Expect(!strcmp(testGetFixtureError("5 size=2 a/b\n"), "unknown name=value field"));
    Expect(!strcmp(testGetFixtureError("5 count=2\n"), "a line has no path"));
    Expect(!strcmp(testGetFixtureError("5 count=2 a/b\n"), "count needs {n} in the path, after the bucket"));
    Expect(!strcmp(testGetFixtureError("5 count=2 {n}/b\n"), "count needs {n} in the path, after the bucket"));
    Expect(!strcmp(testGetFixtureError("5 a\n"), "a path isn't bucket/path"));
    Expect(!strcmp(testGetFixtureError("5 a/\n"), "a path isn't bucket/path"));
}

static RcloneListJob testListRemote(MemoryStack* stack, MemoryStack* scratch, const RcloneS3Remote* s3, Str32 remote)
{
    RcloneListJob job = {0};
    rcListStart(scratch, stack, s3, remote, &job);
    Expect(job.id > 0);
    for (u32 i = 0; i < 500 && !job.isFinished; i += 1)
    {
        Sleep(10);
        rcListPoll(scratch, stack, &job);
    }
    Expect(job.isFinished);
    ExpectEq(job.error.size, 0);
    return job;
}

static void testExpectS3Listings(MemoryStack* stack, MemoryStack* scratch, FILE* fixture, u32 port)
{
    HINTERNET session = WinHttpOpen(L"rclone-app tests", WINHTTP_ACCESS_TYPE_NO_PROXY, 0, 0, 0);
    Require(session);
    WinHttpSetTimeouts(session, 1000, 1000, 1000, 1000);
    HINTERNET connection = WinHttpConnect(session, L"127.0.0.1", (INTERNET_PORT)port, 0);
    RcloneFile expected[32] = {0};
    u32 objectCount = 0;
    if (Expect(connection))
    {
        objectCount = testSeedS3(stack, fixture, connection, expected, ArrayCount(expected));
        WinHttpCloseHandle(connection);
    }
    WinHttpCloseHandle(session);
    Require(objectCount);

    char endpoint[64];
    i32 length = stbsp_snprintf(endpoint, sizeof(endpoint), "http://127.0.0.1:%u", port);
    Str8 endpointText =
    {
        .data = (u8*)endpoint,
        .size = (uptr)length,
    };
    RcloneS3Remote s3 =
    {
        .endpoint = utf8ToStr32(stack, endpointText),
    };
    RcloneS3Remote* remote = &s3;
    Require(objectCount == 16);
    RcloneListJob root = testListRemote(stack, scratch, remote, Str32Lit(""));
    Require(root.fileCount == 1);
    Expect(root.files[0].isDir);
    Expect(str32Equals(root.files[0].name, Str32Lit("fixture-bucket")));
    Expect(str32Equals(root.files[0].path, Str32Lit("fixture-bucket")));

    RcloneListJob bucket = testListRemote(stack, scratch, remote, Str32Lit("fixture-bucket"));
    Require(bucket.fileCount == 4);
    Expect(bucket.files[0].isDir && str32Equals(bucket.files[0].name, Str32Lit("many")));
    Expect(bucket.files[1].isDir && str32Equals(bucket.files[1].name, Str32Lit("sub")));
    Expect(!bucket.files[2].isDir && str32Equals(bucket.files[2].name, Str32Lit("a&b.txt")));
    Expect(!bucket.files[3].isDir && str32Equals(bucket.files[3].name, Str32Lit("empty.txt")));
    ExpectEq(bucket.files[2].size, 5);
    ExpectEq(bucket.files[3].size, 0);
    // NOTE: S3's LastModified: seeded a moment ago.
    i64 nowSeconds = (i64)time(0);
    Expect(bucket.files[2].modifiedTimeSeconds > nowSeconds - 600 && bucket.files[2].modifiedTimeSeconds <= nowSeconds + 60);

    RcloneListJob many = testListRemote(stack, scratch, remote, Str32Lit("fixture-bucket/many"));
    ExpectEq(many.fileCount, 12);
    RcloneListJob sub = testListRemote(stack, scratch, remote, Str32Lit("fixture-bucket/sub"));
    Require(sub.fileCount == 2);
    Expect(sub.files[0].isDir && str32Equals(sub.files[0].name, Str32Lit("deep")));
    RcloneListJob deep = testListRemote(stack, scratch, remote, Str32Lit("fixture-bucket/sub/deep"));
    ExpectEq(deep.fileCount, 1);

    // Every seeded object must still be listed with its original path and size.
    for (u32 i = 0; i < objectCount; i += 1)
    {
        RcloneFile* file = testFindFile(&bucket, expected[i].path);
        if (!file)
        {
            file = testFindFile(&many, expected[i].path);
        }
        if (!file)
        {
            file = testFindFile(&sub, expected[i].path);
        }
        if (!file)
        {
            file = testFindFile(&deep, expected[i].path);
        }
        Expect(file && !file->isDir && file->size == expected[i].size);
    }
}

// NOTE: Windows shows a ":" in a name from S3 as the similar U+FF1A. rclone lists it as ":" again, and finds the file by
// that.
static void testExpectLocalFile(MemoryStack* stack, MemoryStack* scratch, Str8 exeDirectory)
{
    static const i64 MODIFIED_TIME_100NS = 17000000001234567; // NOTE: Unix time in 100 ns.
    Str8 folderPath = str8Concat(stack, exeDirectory, Str8Lit("test-names"));
    Str32 folder = utf8ToStr32(stack, folderPath);
    Str8 path = str8Concat(stack, exeDirectory, Str8Lit("test-names\\a\xEF\xBC\x9A" "b.txt"));
    wchar_t* wideFolder = win32ToWide(stack, folderPath, 0);
    wchar_t* widePath = win32ToWide(stack, path, 0);
    CreateDirectoryW(wideFolder, 0);
    testWriteLocalFile(scratch, path, 4, MODIFIED_TIME_100NS);

    RcloneListJob tree = {0};
    rcListLocalTreeStart(scratch, stack, folder, &tree);
    for (u32 i = 0; i < 500 && !tree.isFinished; i += 1)
    {
        Sleep(10);
        rcListPoll(scratch, stack, &tree);
    }
    Require(tree.fileCount == 1);
    // NOTE: The name as it is on disk: rclone would list its "：" as ":".
    Str32 listedPath = utf8ToStr32(stack, Str8Lit("test-names/a\xEF\xBC\x9A" "b.txt"));
    Expect(str32Equals(tree.files[0].path, listedPath));
    // NOTE: A folder's file and a single one get the same time, to 100 ns.
    SysFileInfo info = sysGetFileInfo(scratch, path);
    ExpectEq(info.modifiedTime100ns, MODIFIED_TIME_100NS);
    ExpectEq(tree.files[0].modifiedTime100ns, info.modifiedTime100ns);

    DeleteFileW(widePath);
    RemoveDirectoryW(wideFolder);
}

// NOTE: rclone starts once per process and can't stop, so all librclone checks are one test.
Test(RcloneInit)
{
    MemoryStack stack = mmStackReserve(Megabytes(16));
    Str8 exeDirectory = testGetExeDirectory(&stack);
    Str8 notStarted = {0};
    ExpectEq(rcCall(&stack, "core/version", "", &notStarted), 0);
    Expect(testContains(notStarted, "\"error\": \"rclone didn't start"));
    HMODULE library = LoadLibraryA("librclone.dll");
    Require(library);
    RcloneLibrary functions =
    {
        .initialize = (RcloneInitializeProc*)GetProcAddress(library, "RcloneInitialize"),
        .rpc = (RcloneRpcProc*)GetProcAddress(library, "RcloneRPC"),
        .freeString = (RcloneFreeStringProc*)GetProcAddress(library, "RcloneFreeString"),
    };
    Require(functions.initialize && functions.rpc && functions.freeString);
    Require(rcInit(&stack, &functions, exeDirectory));

    Str8 output = {0};
    ExpectEq(rcCall(&stack, "core/version", "", &output), RC_STATUS_OK);
    // NOTE: The version go.mod pins, with no "-DEV": BuildRclone.cs sets it.
    Expect(testContains(output, "\"version\": \"v1.76.1\""));

    // NOTE: Our own config next to the exe, never the user's rclone.conf. JSON escapes the backslashes.
    ExpectEq(rcCall(&stack, "config/paths", "", &output), RC_STATUS_OK);
    const char* configPath = testBuildJsonPath(&stack, exeDirectory, "rclone.conf");
    Expect(testContains(output, configPath));

    ExpectEq(rcCall(&stack, "options/get", "{\"blocks\": \"log\"}", &output), RC_STATUS_OK);
    const char* logPath = testBuildJsonPath(&stack, exeDirectory, "rclone.log");
    Expect(testContains(output, logPath));

    ExpectEq(rcCall(&stack, "no/such/call", "", &output), 404);

    char fixturePath[MAX_PATH];
    stbsp_snprintf(fixturePath, sizeof(fixturePath), "%.*sS3Fixture.txt", (int)exeDirectory.size, (char*)exeDirectory.data);
    FILE* fixture = fopen(fixturePath, "rb");
    Require(fixture);

    MemoryStack scratch = mmStackReserve(Megabytes(16));
    const char* startInput = "{\"type\":\"s3\",\"fs\":\":memory:\",\"addr\":\"127.0.0.1:0\",\"auth_key\":\"\",\"vfs_cache_mode\":\"off\"}";

    if (ExpectEq(rcCall(&stack, "serve/start", startInput, &output), RC_STATUS_OK))
    {
        JsonReader json =
        {
            .at = output.data,
            .end = output.data + output.size,
        };
        Str8 serverId = {0};
        Str8 serverAddress = {0};
        Str8 key = {0};
        while (jsonNextMember(&json, &key))
        {
            if (jsonKeyIs(key, "id"))
            {
                serverId = utf8FromStr32(&stack, jsonReadString(&stack, &json));
            }
            else if (jsonKeyIs(key, "addr"))
            {
                serverAddress = utf8FromStr32(&stack, jsonReadString(&stack, &json));
            }
            else
            {
                jsonSkipValue(&json);
            }
        }

        u32 port = 0;
        char address[32];
        stbsp_snprintf(address, sizeof(address), "%.*s", (int)serverAddress.size, (char*)serverAddress.data);
        if (Expect(!json.hasFailed && sscanf_s(address, "127.0.0.1:%u", &port) == 1 && port > 0 && port <= 65535))
        {
            testExpectS3Listings(&stack, &scratch, fixture, port);
        }

        if (Expect(serverId.size && serverId.size < 32))
        {
            char stopInput[48];
            stbsp_snprintf(stopInput, sizeof(stopInput), "{\"id\":\"%.*s\"}", (int)serverId.size, (char*)serverId.data);
            ExpectEq(rcCall(&stack, "serve/stop", stopInput, &output), RC_STATUS_OK);
        }
    }
    fclose(fixture);

    testExpectLocalFile(&stack, &scratch, exeDirectory);

    // NOTE: A secret without a key fails in rclone before any request.
    RcloneS3Remote halfKey =
    {
        .endpoint = Str32Lit("http://127.0.0.1:1"),
        .secretAccessKey = Str32Lit("secret"),
    };
    RcloneListJob job = {0};
    rcListStart(&scratch, &stack, &halfKey, Str32Lit(""), &job);
    for (u32 i = 0; i < 500 && !job.isFinished; i += 1)
    {
        Sleep(10);
        rcListPoll(&scratch, &stack, &job);
    }
    Expect(job.isFinished && str32Equals(job.error, Str32Lit("access_key_id not found")));
    ExpectEq(scratch.used, 0);
    sysFreePages(scratch.memory);
    sysFreePages(stack.memory);
}
