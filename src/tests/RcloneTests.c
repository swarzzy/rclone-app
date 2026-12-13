// librclone.dll from librclone/, copied next to the tests exe by the build. testContains is in UiTests.c.

#include <winhttp.h>

#include "S3Fixture.c"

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

static b32 testCheckNames(RcloneFile* files, const char* names)
{
    // NOTE: names is the expected order, one ASCII name each, separated by spaces.
    u32 i = 0;
    const char* at = names;
    while (*at)
    {
        const char* end = at;
        while (*end && *end != ' ')
        {
            end += 1;
        }
        Str32 name = files[i].name;
        if (name.size != (uptr)(end - at))
        {
            return 0;
        }
        for (uptr c = 0; c < name.size; c += 1)
        {
            if (name.data[c] != (u8)at[c])
            {
                return 0;
            }
        }
        i += 1;
        at = *end ? end + 1 : end;
    }
    return 1;
}

Test(RcloneSortFiles)
{
    RcloneFile files[] =
    {
        {
            .name = Str32Lit("b"),
            .isDir = 1,
        },
        {
            .name = Str32Lit("A"),
            .isDir = 1,
        },
        {
            .name = Str32Lit("b.txt"),
            .size = 5,
        },
        {
            .name = Str32Lit("B.txt"),
            .size = 5,
        },
        {
            .name = Str32Lit("a.txt"),
            .size = 300,
        },
        {
            .name = Str32Lit("C"),
            .size = 0,
        },
        {
            .name = Str32Lit("a"),
            .size = 40,
        },
    };
    u32 count = ArrayCount(files);
    rcSortFiles(files, count, RcloneSort_NameAscending);
    Expect(testCheckNames(files, "A b a a.txt B.txt b.txt C"));
    rcSortFiles(files, count, RcloneSort_NameDescending);
    Expect(testCheckNames(files, "b A C b.txt B.txt a.txt a"));
    rcSortFiles(files, count, RcloneSort_SizeAscending);
    Expect(testCheckNames(files, "A b C B.txt b.txt a a.txt"));
    rcSortFiles(files, count, RcloneSort_SizeDescending);
    Expect(testCheckNames(files, "A b a.txt a b.txt B.txt C"));
    rcSortFiles(files, 0, RcloneSort_SizeDescending);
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

static u32 testSeedS3(MemoryStack* stack, FILE* fixture, HINTERNET connection, RcloneFile* files, u32 capacity)
{
    S3FixtureObject object = {0};
    const char* error = 0;
    u32 count = 0;
    while (s3SeedNext(fixture, connection, &object, &error))
    {
        if (!Expect(count < capacity))
        {
            return 0;
        }
        files[count].path = utf8ToStr32(stack, object.path);
        files[count].size = (i64)object.size;
        count += 1;
    }
    return Expect(!error) ? count : 0;
}

static const char* testFixtureError(const char* text)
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
    b32 seeded = s3SeedNext(file, 0, &object, &error);
    fclose(file);
    Expect(!seeded && object.lineNumber == 1);
    return error ? error : "";
}

Test(S3FixtureBadLines)
{
    Expect(!strcmp(testFixtureError("x a/b\n"), "a line doesn't start with a size in bytes and a space"));
    Expect(!strcmp(testFixtureError("5 count=0 a/{n}\n"), "count isn't a number from 1 to 1000000"));
    Expect(!strcmp(testFixtureError("5 count=1000001 a/{n}\n"), "count isn't a number from 1 to 1000000"));
    Expect(!strcmp(testFixtureError("5 count=2x a/{n}\n"), "count isn't a number from 1 to 1000000"));
    Expect(!strcmp(testFixtureError("5 size=2 a/b\n"), "unknown name=value field"));
    Expect(!strcmp(testFixtureError("5 count=2\n"), "a line has no path"));
    Expect(!strcmp(testFixtureError("5 count=2 a/b\n"), "count needs {n} in the path, after the bucket"));
    Expect(!strcmp(testFixtureError("5 count=2 {n}/b\n"), "count needs {n} in the path, after the bucket"));
    Expect(!strcmp(testFixtureError("5 a\n"), "a path isn't bucket/path"));
    Expect(!strcmp(testFixtureError("5 a/\n"), "a path isn't bucket/path"));
}

static RcloneListJob testListRemote(MemoryStack* stack, MemoryStack* scratch, Str8 fs, Str32 remote)
{
    RcloneListJob job = {0};
    rcListStart(scratch, stack, fs, remote, &job);
    Expect(job.id > 0);
    for (u32 i = 0; i < 500 && !job.finished; i += 1)
    {
        Sleep(10);
        rcListPoll(scratch, stack, &job);
    }
    Expect(job.finished);
    ExpectEq(job.error.size, 0);
    return job;
}

static void testListS3(MemoryStack* stack, MemoryStack* scratch, FILE* fixture, u32 port)
{
    HINTERNET session = WinHttpOpen(L"rclone-app tests", WINHTTP_ACCESS_TYPE_NO_PROXY, 0, 0, 0);
    Require(session);
    WinHttpSetTimeouts(session, 1000, 1000, 1000, 1000);
    HINTERNET connection = WinHttpConnect(session, L"127.0.0.1", (INTERNET_PORT)port, 0);
    RcloneFile expected[32] = {0};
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
    Require(count == 16);
    RcloneListJob root = testListRemote(stack, scratch, fs, Str32Lit(""));
    Require(root.fileCount == 1);
    Expect(root.files[0].isDir);
    Expect(str32Equals(root.files[0].name, Str32Lit("fixture-bucket")));
    Expect(str32Equals(root.files[0].path, Str32Lit("fixture-bucket")));

    RcloneListJob bucket = testListRemote(stack, scratch, fs, Str32Lit("fixture-bucket"));
    Require(bucket.fileCount == 4);
    Expect(bucket.files[0].isDir && str32Equals(bucket.files[0].name, Str32Lit("many")));
    Expect(bucket.files[1].isDir && str32Equals(bucket.files[1].name, Str32Lit("sub")));
    Expect(!bucket.files[2].isDir && str32Equals(bucket.files[2].name, Str32Lit("a&b.txt")));
    Expect(!bucket.files[3].isDir && str32Equals(bucket.files[3].name, Str32Lit("empty.txt")));
    ExpectEq(bucket.files[2].size, 5);
    ExpectEq(bucket.files[3].size, 0);

    RcloneListJob many = testListRemote(stack, scratch, fs, Str32Lit("fixture-bucket/many"));
    ExpectEq(many.fileCount, 12);
    RcloneListJob sub = testListRemote(stack, scratch, fs, Str32Lit("fixture-bucket/sub"));
    Require(sub.fileCount == 2);
    Expect(sub.files[0].isDir && str32Equals(sub.files[0].name, Str32Lit("deep")));
    RcloneListJob deep = testListRemote(stack, scratch, fs, Str32Lit("fixture-bucket/sub/deep"));
    ExpectEq(deep.fileCount, 1);

    // Every seeded object must still be listed with its original path and size.
    for (u32 i = 0; i < count; i += 1)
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
    rcListStart(&scratch, &stack, Str8Lit("nosuchremote:"), Str32Lit(""), &job);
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
