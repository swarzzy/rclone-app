// librclone.dll from librclone/, copied next to the tests exe by the build. testContains is in UiTests.c.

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

static b32 testStr8Is(Str8 s, const char* text)
{
    return s.size == strlen(text) && memcmp(s.data, text, s.size) == 0;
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
        "{\"Size\": 0, \"Path\": \"b\\/c.txt\"}"
        "]}, \"success\": true, \"startTime\": \"t\"}";
    job = testParseList(&stack, status, &ok);
    Expect(ok);
    Expect(job.finished);
    ExpectEq(job.error.size, 0);
    Require(job.fileCount == 2);
    Expect(testStr8Is(job.files[0].path, "bucket/a \"q\" \\ & \xC3\xBC \xF0\x9F\x98\x80"));
    ExpectEq(job.files[0].size, 5368709120ll);
    Expect(testStr8Is(job.files[1].path, "b/c.txt"));
    ExpectEq(job.files[1].size, 0);

    job = testParseList(&stack, "{\"error\": \"didn't find section in config file (\\\"s3\\\")\", \"finished\": true, \"output\": {}, \"success\": false}", &ok);
    Expect(ok);
    Expect(testStr8Is(job.error, "didn't find section in config file (\"s3\")"));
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

static void testWriteFile(Str8 directory, const char* name, u32 size)
{
    char path[MAX_PATH];
    stbsp_snprintf(path, sizeof(path), "%.*s%s", (int)directory.size, (char*)directory.data, name);
    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    char bytes[64] = {0};
    DWORD written = 0;
    WriteFile(file, bytes, size, &written, 0);
    CloseHandle(file);
}

static RcloneFile* testFindFile(RcloneListJob* job, const char* path)
{
    for (u32 i = 0; i < job->fileCount; i += 1)
    {
        if (testStr8Is(job->files[i].path, path))
        {
            return &job->files[i];
        }
    }
    return 0;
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

    // NOTE: A listing as the app runs it, on a local folder: started as a job, polled until done.
    char folder[MAX_PATH];
    stbsp_snprintf(folder, sizeof(folder), "%.*slist-test\\", (int)exeDirectory.size, (char*)exeDirectory.data);
    CreateDirectoryA(folder, 0);
    char subfolder[MAX_PATH];
    stbsp_snprintf(subfolder, sizeof(subfolder), "%ssub", folder);
    CreateDirectoryA(subfolder, 0);
    Str8 fs =
    {
        .data = (u8*)folder,
        .size = strlen(folder),
    };
    testWriteFile(fs, "a&b.txt", 5);
    testWriteFile(fs, "sub\\c.bin", 40);
    RcloneListJob job = {0};
    MemoryStack scratch = mmStackReserve(Megabytes(16));
    rcListStart(&scratch, &stack, fs, &job);
    Expect(job.id > 0);
    for (u32 i = 0; i < 500 && !job.finished; i += 1)
    {
        Sleep(10);
        rcListPoll(&scratch, &stack, &job);
    }
    Require(job.finished);
    ExpectEq(job.error.size, 0);
    ExpectEq(job.fileCount, 2);
    RcloneFile* a = testFindFile(&job, "a&b.txt");
    RcloneFile* c = testFindFile(&job, "sub/c.bin");
    Expect(a && a->size == 5);
    Expect(c && c->size == 40);

    rcListStart(&scratch, &stack, Str8Lit("nosuchremote:"), &job);
    for (u32 i = 0; i < 500 && !job.finished; i += 1)
    {
        Sleep(10);
        rcListPoll(&scratch, &stack, &job);
    }
    Expect(job.finished && testContains(job.error, "didn't find section in config file"));
    ExpectEq(scratch.used, 0);
}
