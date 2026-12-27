// Remote file source tests (RemoteFileSource.c), on the rclone stub below.

#define MM_SCOPE_NAME "RcloneStub"

// rclone stub (#57): an RcloneLibrary whose RcloneRPC answers the rc calls the app makes, in rclone's reply shapes,
// from a list of objects. Each test calls testUseRcloneStub, which resets it and makes it rclone for the process.
// Listings run as jobs: job/status says "not finished" unfinishedPollCount times, then gives the listing, or error.
// A recursive one gives the test's own items (tree). operations/check, a comparison, gives comparison and
// comparisonStatus, also after a listing started.
// operations/copyfile jobs (transfers) say "not finished" copyUnfinishedPollCount times, with TEST_STUB_COPY_STEP more
// bytes in core/stats each time, then succeed, or fail with
// copyError. A stopped one says it once more, then fails.

#define TEST_STUB_MODIFIED_TIME 1765000000 // NOTE: 2025-12-06 05:46:40 UTC.
#define TEST_STUB_HUGE_COUNT 10050
#define TEST_STUB_MAX_COPY_JOBS 256
#define TEST_STUB_COPY_STEP 10

typedef struct TestStubObject
{
    const char* key; // NOTE: "bucket/path", UTF-8.
    i64 size;
} TestStubObject;

static const TestStubObject g_TestStubObjects[] =
{
    {"fake-bucket/.dir", 0},
    {"fake-bucket/a&b.txt", 5},
    {"fake-bucket/B.txt", 2000},
    {"fake-bucket/empty.txt", 0},
    {"fake-bucket/many/file1.txt", 3},
    {"fake-bucket/many/file2.txt", 4},
    {"fake-bucket/sub/.dir", 0},
    {"fake-bucket/sub/café.bin", 40},
    {"fake-bucket/sub/deep/x.txt", 7},
    {"other-bucket/other.txt", 9},
};

static struct
{
    u32 unfinishedPollCount;
    const char* error;
    i64 lastJobId;
    i64 runningJobId;
    u32 pollsLeft;
    const char* tree; // NOTE: The items a recursive listing gives, as rclone writes them.
    b32 isTreeListing;
    const char* comparison; // NOTE: The report of operations/check, as rclone writes it.
    const char* comparisonStatus;
    i64 comparisonJobId;
    char lastCompareInput[1024];
    const char* mkdirError;
    char mkdirInputs[1024]; // NOTE: Every operations/mkdir input, one per line.
    i64 stoppedJobId;
    char remote[256]; // NOTE: The running listing's path, UTF-8.
    char lastListInput[1024];
    const char* statItem; // NOTE: What operations/stat finds, as rclone writes it. 0 is "null", no file.
    i64 statJobId;
    char lastStatInput[1024];
    u32 copyUnfinishedPollCount;
    const char* copyError;
    i64 copyJobIds[TEST_STUB_MAX_COPY_JOBS];
    u32 copyPollsLeft[TEST_STUB_MAX_COPY_JOBS];
    b32 isCopyStopped[TEST_STUB_MAX_COPY_JOBS];
    b32 isStopTooLate; // NOTE: Stopped copies complete anyway.
    u32 copyJobCount;
    u32 runningCopyCount; // NOTE: Started and not yet finished.
    u32 deletedStatsCount;
    char lastCopyInput[2048];
    MemoryStack replyStack;
} g_RcloneStub;

static void testStubInitialize(void)
{
}

static void testStubFreeString(char* text)
{
    (void)text;
}

static char* testStubPrintf(const char* format, ...)
{
    MemoryStack* stack = &g_RcloneStub.replyStack;
    va_list args;
    va_start(args, format);
    uptr room = stack->size - stack->used;
    char* at = (char*)stack->memory + stack->used;
    i32 length = stbsp_vsnprintf(at, (int)room, format, args);
    va_end(args);
    Assert(length >= 0 && (uptr)length + 1 < room);
    stack->used += (uptr)length;
    return at;
}

// NOTE: One listing entry, for a key in the remote's directory, or deeper: then its first directory, once in a row.
// isDirPass picks which of the two this pass prints.
static void testStubPrintEntry(const char* key, i64 size, b32 isDirPass, b32* isFirst, const char** lastDir, uptr* lastDirSize)
{
    const char* remote = g_RcloneStub.remote;
    uptr remoteSize = strlen(remote);
    if (remoteSize && (strncmp(key, remote, remoteSize) || key[remoteSize] != '/'))
    {
        return;
    }
    const char* name = key + (remoteSize ? remoteSize + 1 : 0);
    const char* slash = strchr(name, '/');
    if ((!remoteSize && !slash) || !!slash != !!isDirPass)
    {
        return;
    }
    uptr pathSize = slash ? (uptr)(slash - key) : strlen(key);
    if (slash)
    {
        if (*lastDir && *lastDirSize == pathSize && !strncmp(*lastDir, key, pathSize))
        {
            return;
        }
        *lastDir = key;
        *lastDirSize = pathSize;
    }
    uptr nameSize = slash ? (uptr)(slash - name) : strlen(name);
    testStubPrintf("%s{\"Path\": \"%.*s\", \"Name\": \"%.*s\", \"Size\": %lld, \"ModTime\": \"%s\", \"IsDir\": %s}",
        *isFirst ? "" : ", ", (int)pathSize, key, (int)nameSize, name, slash ? -1LL : (long long)size,
        slash ? "2000-01-01T00:00:00Z" : "2025-12-06T05:46:40.123000000Z", slash ? "true" : "false");
    *isFirst = 0;
}

static char* testStubListing(void)
{
    char* reply = testStubPrintf("{\"finished\": true, \"success\": true, \"error\": \"\", \"output\": {\"list\": [");
    b32 isFirst = 1;
    const char* lastDir = 0;
    uptr lastDirSize = 0;
    // NOTE: Directories first, as rclone's listings of S3 come.
    for (u32 pass = 0; pass < 2; pass += 1)
    {
        b32 isDirPass = pass == 0;
        for (u32 i = 0; i < ArrayCount(g_TestStubObjects); i += 1)
        {
            testStubPrintEntry(g_TestStubObjects[i].key, g_TestStubObjects[i].size, isDirPass, &isFirst, &lastDir, &lastDirSize);
        }
        if (isDirPass && !strcmp(g_RcloneStub.remote, "fake-bucket"))
        {
            testStubPrintEntry("fake-bucket/huge/x", 0, isDirPass, &isFirst, &lastDir, &lastDirSize);
        }
    }
    if (!strcmp(g_RcloneStub.remote, "fake-bucket/huge"))
    {
        for (u32 i = 0; i < TEST_STUB_HUGE_COUNT; i += 1)
        {
            char key[64];
            stbsp_snprintf(key, sizeof(key), "fake-bucket/huge/file%u.txt", i + 1);
            // NOTE: Varied sizes, so a size sort reorders the files.
            testStubPrintEntry(key, 3 + i * 7919 % 100000, 0, &isFirst, &lastDir, &lastDirSize);
        }
    }
    testStubPrintf("]}}");
    return reply;
}

static i64 testStubReadJobId(char* input)
{
    JsonReader json =
    {
        .at = (u8*)input,
        .end = (u8*)input + strlen(input),
    };
    i64 jobId = 0;
    Str8 key = {0};
    while (jsonNextMember(&json, &key))
    {
        if (jsonKeyIs(key, "jobid"))
        {
            jobId = jsonInteger(&json);
        }
        else
        {
            jsonSkipValue(&json);
        }
    }
    return jobId;
}

// NOTE: copyJobCount when it isn't a copy job, or it was stopped.
static u32 testStubFindCopyJob(i64 jobId)
{
    u32 index = 0;
    while (index < g_RcloneStub.copyJobCount && g_RcloneStub.copyJobIds[index] != jobId)
    {
        index += 1;
    }
    return index;
}

static RcloneRpcResult testStubRpc(char* method, char* input)
{
    g_RcloneStub.replyStack.used = 0;
    RcloneRpcResult result = {.status = 200};
    MemoryStack* stack = &g_RcloneStub.replyStack;
    JsonReader json =
    {
        .at = (u8*)input,
        .end = (u8*)input + strlen(input),
    };
    if (!strcmp(method, "config/setpath") || !strcmp(method, "options/set"))
    {
        result.output = testStubPrintf("{}");
    }
    else if (!strcmp(method, "operations/list"))
    {
        stbsp_snprintf(g_RcloneStub.lastListInput, sizeof(g_RcloneStub.lastListInput), "%s", input);
        Str8 key = {0};
        while (jsonNextMember(&json, &key))
        {
            if (jsonKeyIs(key, "remote"))
            {
                MemoryStackMark mark = mmStackGetMark(stack);
                Str8 remote = utf8FromStr32(stack, jsonString(stack, &json));
                stbsp_snprintf(g_RcloneStub.remote, sizeof(g_RcloneStub.remote), "%.*s", (int)remote.size, (char*)remote.data);
                mmStackRewind(stack, mark);
            }
            else
            {
                jsonSkipValue(&json);
            }
        }
        g_RcloneStub.isTreeListing = strstr(input, "\"recurse\": true") != 0;
        g_RcloneStub.lastJobId += 1;
        g_RcloneStub.runningJobId = g_RcloneStub.lastJobId;
        g_RcloneStub.pollsLeft = g_RcloneStub.unfinishedPollCount;
        result.output = testStubPrintf("{\"jobid\": %lld}", (long long)g_RcloneStub.lastJobId);
    }
    else if (!strcmp(method, "operations/check"))
    {
        stbsp_snprintf(g_RcloneStub.lastCompareInput, sizeof(g_RcloneStub.lastCompareInput), "%s", input);
        g_RcloneStub.lastJobId += 1;
        g_RcloneStub.runningJobId = g_RcloneStub.lastJobId;
        g_RcloneStub.comparisonJobId = g_RcloneStub.lastJobId;
        g_RcloneStub.pollsLeft = g_RcloneStub.unfinishedPollCount;
        result.output = testStubPrintf("{\"jobid\": %lld}", (long long)g_RcloneStub.lastJobId);
    }
    else if (!strcmp(method, "operations/stat"))
    {
        stbsp_snprintf(g_RcloneStub.lastStatInput, sizeof(g_RcloneStub.lastStatInput), "%s", input);
        g_RcloneStub.lastJobId += 1;
        g_RcloneStub.runningJobId = g_RcloneStub.lastJobId;
        g_RcloneStub.statJobId = g_RcloneStub.lastJobId;
        g_RcloneStub.pollsLeft = g_RcloneStub.unfinishedPollCount;
        result.output = testStubPrintf("{\"jobid\": %lld}", (long long)g_RcloneStub.lastJobId);
    }
    else if (!strcmp(method, "operations/mkdir"))
    {
        uptr usedSize = strlen(g_RcloneStub.mkdirInputs);
        stbsp_snprintf(g_RcloneStub.mkdirInputs + usedSize, (int)(sizeof(g_RcloneStub.mkdirInputs) - usedSize), "%s\n", input);
        result.status = g_RcloneStub.mkdirError ? 500 : 200;
        result.output = testStubPrintf("{\"error\": \"%s\"}", g_RcloneStub.mkdirError ? g_RcloneStub.mkdirError : "");
    }
    else if (!strcmp(method, "operations/copyfile"))
    {
        Assert(g_RcloneStub.copyJobCount < TEST_STUB_MAX_COPY_JOBS);
        stbsp_snprintf(g_RcloneStub.lastCopyInput, sizeof(g_RcloneStub.lastCopyInput), "%s", input);
        g_RcloneStub.lastJobId += 1;
        g_RcloneStub.copyJobIds[g_RcloneStub.copyJobCount] = g_RcloneStub.lastJobId;
        g_RcloneStub.copyPollsLeft[g_RcloneStub.copyJobCount] = g_RcloneStub.copyUnfinishedPollCount;
        g_RcloneStub.copyJobCount += 1;
        g_RcloneStub.runningCopyCount += 1;
        result.output = testStubPrintf("{\"jobid\": %lld}", (long long)g_RcloneStub.lastJobId);
    }
    else if (!strcmp(method, "core/stats") || !strcmp(method, "core/stats-delete"))
    {
        i64 jobId = 0;
        Str8 key = {0};
        while (jsonNextMember(&json, &key))
        {
            MemoryStackMark mark = mmStackGetMark(stack);
            Str8 group = utf8FromStr32(stack, jsonString(stack, &json));
            if (jsonKeyIs(key, "group") && group.size > 4 && !memcmp(group.data, "job/", 4))
            {
                jobId = strtoll((char*)group.data + 4, 0, 10);
            }
            mmStackRewind(stack, mark);
        }
        u32 copyIndex = testStubFindCopyJob(jobId);
        if (copyIndex == g_RcloneStub.copyJobCount)
        {
            result.status = 500;
            result.output = testStubPrintf("{\"error\": \"no such group\"}");
        }
        else if (!strcmp(method, "core/stats-delete"))
        {
            g_RcloneStub.deletedStatsCount += 1;
            result.output = testStubPrintf("{}");
        }
        else
        {
            u32 pollsDone = g_RcloneStub.copyUnfinishedPollCount - g_RcloneStub.copyPollsLeft[copyIndex];
            result.output = testStubPrintf("{\"bytes\": %u, \"speed\": 1536.75, \"transfers\": 0}", pollsDone * TEST_STUB_COPY_STEP);
        }
    }
    else if ((!strcmp(method, "job/status") || !strcmp(method, "job/stop")) && testStubFindCopyJob(testStubReadJobId(input)) < g_RcloneStub.copyJobCount)
    {
        u32 copyIndex = testStubFindCopyJob(testStubReadJobId(input));
        i64 jobId = g_RcloneStub.copyJobIds[copyIndex];
        if (!strcmp(method, "job/stop"))
        {
            g_RcloneStub.stoppedJobId = jobId;
            // NOTE: Like rclone: it answers at once and the job finishes with an error a little later.
            g_RcloneStub.isCopyStopped[copyIndex] = 1;
            g_RcloneStub.copyPollsLeft[copyIndex] = 1;
            result.output = testStubPrintf("{}");
        }
        else if (g_RcloneStub.copyPollsLeft[copyIndex])
        {
            g_RcloneStub.copyPollsLeft[copyIndex] -= 1;
            result.output = testStubPrintf("{\"finished\": false, \"id\": %lld}", (long long)jobId);
        }
        else
        {
            // NOTE: A finished job stays finished: answering again doesn't count it twice.
            if (g_RcloneStub.copyPollsLeft[copyIndex] != (u32)-1)
            {
                g_RcloneStub.copyPollsLeft[copyIndex] = (u32)-1;
                g_RcloneStub.runningCopyCount -= 1;
            }
            b32 didStop = g_RcloneStub.isCopyStopped[copyIndex] && !g_RcloneStub.isStopTooLate;
            const char* error = didStop ? "context canceled" : g_RcloneStub.copyError;
            result.output = testStubPrintf("{\"finished\": true, \"success\": %s, \"error\": \"%s\", \"output\": {}}",
                error ? "false" : "true", error ? error : "");
        }
    }
    else if (!strcmp(method, "job/status") || !strcmp(method, "job/stop"))
    {
        i64 jobId = 0;
        Str8 key = {0};
        while (jsonNextMember(&json, &key))
        {
            if (jsonKeyIs(key, "jobid"))
            {
                jobId = jsonInteger(&json);
            }
            else
            {
                jsonSkipValue(&json);
            }
        }
        if (jobId != g_RcloneStub.runningJobId && jobId != g_RcloneStub.comparisonJobId)
        {
            result.status = 500;
            result.output = testStubPrintf("{\"error\": \"job not found\"}");
        }
        else if (!strcmp(method, "job/stop"))
        {
            g_RcloneStub.stoppedJobId = jobId;
            g_RcloneStub.runningJobId = 0;
            result.output = testStubPrintf("{}");
        }
        else if (g_RcloneStub.pollsLeft)
        {
            g_RcloneStub.pollsLeft -= 1;
            result.output = testStubPrintf("{\"finished\": false, \"id\": %lld}", (long long)jobId);
        }
        else if (g_RcloneStub.error)
        {
            result.output = testStubPrintf("{\"finished\": true, \"success\": false, \"error\": \"%s\", \"output\": {}}",
                g_RcloneStub.error);
        }
        else if (jobId == g_RcloneStub.statJobId)
        {
            result.output = testStubPrintf("{\"finished\": true, \"success\": true, \"error\": \"\", \"output\": {\"item\": %s}}",
                g_RcloneStub.statItem ? g_RcloneStub.statItem : "null");
        }
        else if (jobId == g_RcloneStub.comparisonJobId)
        {
            result.output = testStubPrintf("{\"finished\": true, \"success\": true, \"error\": \"\", \"output\": {\"combined\": [%s], "
                "\"hashType\": \"md5\", \"status\": \"%s\", \"success\": false}}", g_RcloneStub.comparison, g_RcloneStub.comparisonStatus);
        }
        else if (g_RcloneStub.isTreeListing)
        {
            result.output = testStubPrintf("{\"finished\": true, \"success\": true, \"error\": \"\", \"output\": {\"list\": [%s]}}", g_RcloneStub.tree);
        }
        else
        {
            result.output = testStubListing();
        }
    }
    else
    {
        result.status = 404;
        result.output = testStubPrintf("{\"error\": \"couldn't find method\"}");
    }
    return result;
}

static void testUseRcloneStub(void)
{
    MemoryStack replyStack = g_RcloneStub.replyStack;
    memset(&g_RcloneStub, 0, sizeof(g_RcloneStub));
    g_RcloneStub.replyStack = replyStack.memory ? replyStack : mmStackReserve(Megabytes(8));
    // NOTE: Commit it all, so testStubPrintf can write past used.
    mmStackPush(&g_RcloneStub.replyStack, g_RcloneStub.replyStack.size);
    g_RcloneStub.replyStack.used = 0;
    static const RcloneLibrary stub =
    {
        .initialize = testStubInitialize,
        .rpc = testStubRpc,
        .freeString = testStubFreeString,
    };
    MemoryStack scratch = mmStackReserve(Kilobytes(64));
    Expect(rcInit(&scratch, &stub, Str8Lit("C:\\stub\\")));
    sysFreePages(scratch.memory);
}

typedef struct TestRemote
{
    RemoteFileSource source;
    MemoryStack scratch;
} TestRemote;

static void testCreateRemote(TestRemote* remote, MemoryStack stack)
{
    testUseRcloneStub();
    remote->scratch = mmStackReserve(Megabytes(16));
    remoteCreate(&remote->source, stack, &remote->scratch);
    RemoteConnection connection =
    {
        .endpoint = Str32Lit("http://stub.example"),
        .region = Str32Lit("stub-region"),
        .accessKeyId = Str32Lit("stub-key"),
        .secret = Str32Lit("stub \"secret\""),
    };
    remoteSetConnection(&remote->source, &connection);
}

static void testFreeRemote(TestRemote* remote)
{
    ExpectEq(remote->scratch.used, 0);
    sysFreePages(remote->scratch.memory);
    sysFreePages(remote->source.stack.memory);
}

static RemoteListDirResult testFinishListing(RemoteFileSource* source)
{
    RemoteListDirResult result = {0};
    for (u32 i = 0; i < 10 && !result.isFinished; i += 1)
    {
        result = remotePollListDir(source);
    }
    Expect(result.isFinished);
    return result;
}

Test(RemoteFileSourceLists)
{
    TestRemote remote = {0};
    testCreateRemote(&remote, mmStackReserve(Megabytes(16)));
    g_RcloneStub.unfinishedPollCount = 2;
    remoteStartListDir(&remote.source, Str32Lit("fake-bucket"));
    // NOTE: The fs is the connection's settings, JSON-escaped; the path goes as the remote.
    Expect(strstr(g_RcloneStub.lastListInput, "\"endpoint\": \"http://stub.example\", \"region\": \"stub-region\", "
        "\"access_key_id\": \"stub-key\", \"secret_access_key\": \"stub \\\"secret\\\"\", "
        "\"description\": \"listing\"}"));
    Expect(!strcmp(g_RcloneStub.remote, "fake-bucket"));
    Expect(!remotePollListDir(&remote.source).isFinished);
    Expect(!remotePollListDir(&remote.source).isFinished);
    RemoteListDirResult result = remotePollListDir(&remote.source);
    Require(result.isFinished);
    ExpectEq(result.error.size, 0);
    // NOTE: .dir is hidden.
    RemoteListing* listing = &result.listing;
    Require(listing->childDirCount == 3 && listing->fileCount == 3);
    Expect(listing->hasDirMarker);
    Expect(str32Equals(listing->childDirNames[0], Str32Lit("fake-bucket/many")));
    Expect(str32Equals(listing->childDirNames[1], Str32Lit("fake-bucket/sub")));
    Expect(str32Equals(listing->childDirNames[2], Str32Lit("fake-bucket/huge")));
    Expect(str32Equals(listing->files[0].key, Str32Lit("fake-bucket/a&b.txt")));
    ExpectEq(listing->files[0].size, 5);
    ExpectEq(listing->files[0].modifiedTime, TEST_STUB_MODIFIED_TIME);
    Expect(str32Equals(listing->files[1].key, Str32Lit("fake-bucket/B.txt")));
    ExpectEq(listing->files[1].size, 2000);
    Expect(str32Equals(listing->files[2].key, Str32Lit("fake-bucket/empty.txt")));
    Expect(!remotePollListDir(&remote.source).isFinished);

    // NOTE: A directory that holds only .dir lists empty; the path can point into the last listing.
    remoteStartListDir(&remote.source, listing->childDirNames[1]);
    Expect(!strcmp(g_RcloneStub.remote, "fake-bucket/sub"));
    result = testFinishListing(&remote.source);
    Require(result.listing.childDirCount == 1 && result.listing.fileCount == 1);
    Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("fake-bucket/sub/deep")));
    Expect(str32Equals(result.listing.files[0].key, Str32Lit("fake-bucket/sub/café.bin")));
    testFreeRemote(&remote);
}

Test(RemoteFileSourceListsBuckets)
{
    TestRemote remote = {0};
    testCreateRemote(&remote, mmStackReserve(Megabytes(16)));
    remoteStartListDir(&remote.source, Str32Lit(""));
    RemoteListDirResult result = testFinishListing(&remote.source);
    Require(result.listing.childDirCount == 2);
    ExpectEq(result.listing.fileCount, 0);
    Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("fake-bucket")));
    Expect(str32Equals(result.listing.childDirNames[1], Str32Lit("other-bucket")));
    testFreeRemote(&remote);
}

Test(RemoteFileSourceListError)
{
    TestRemote remote = {0};
    testCreateRemote(&remote, mmStackReserve(Megabytes(16)));
    g_RcloneStub.error = "AccessDenied: Access Denied";
    remoteStartListDir(&remote.source, Str32Lit("fake-bucket"));
    RemoteListDirResult result = testFinishListing(&remote.source);
    Expect(str32Equals(result.error, Str32Lit("AccessDenied: Access Denied")));
    ExpectEq(result.listing.childDirCount + result.listing.fileCount, 0);

    // NOTE: rclone not answering the start: its rc error comes on the first poll.
    g_RcloneStub.error = 0;
    RcloneLibrary none = {0};
    MemoryStack scratch = mmStackReserve(Kilobytes(64));
    rcInit(&scratch, &none, Str8Lit(""));
    sysFreePages(scratch.memory);
    remoteStartListDir(&remote.source, Str32Lit("fake-bucket"));
    result = remotePollListDir(&remote.source);
    Expect(result.isFinished && str32Equals(result.error, Str32Lit("rclone didn't start, see the log next to the exe")));
    testFreeRemote(&remote);
}

Test(RemoteFileSourceCancel)
{
    TestRemote remote = {0};
    testCreateRemote(&remote, mmStackReserve(Megabytes(16)));
    g_RcloneStub.unfinishedPollCount = 1;
    remoteStartListDir(&remote.source, Str32Lit("fake-bucket"));
    i64 firstJobId = g_RcloneStub.runningJobId;
    remoteCancelListDir(&remote.source);
    ExpectEq(g_RcloneStub.stoppedJobId, firstJobId);
    Expect(!remotePollListDir(&remote.source).isFinished);

    // NOTE: A new start stops the running listing.
    remoteStartListDir(&remote.source, Str32Lit("fake-bucket"));
    i64 secondJobId = g_RcloneStub.runningJobId;
    Expect(secondJobId != firstJobId);
    remoteStartListDir(&remote.source, Str32Lit(""));
    ExpectEq(g_RcloneStub.stoppedJobId, secondJobId);
    RemoteListDirResult result = testFinishListing(&remote.source);
    ExpectEq(result.listing.childDirCount, 2);
    // NOTE: A finished listing has no job to stop.
    remoteCancelListDir(&remote.source);
    ExpectEq(g_RcloneStub.stoppedJobId, secondJobId);
    testFreeRemote(&remote);
}
#undef MM_SCOPE_NAME
