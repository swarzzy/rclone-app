// Delete tests (FileDelete.c), on the rclone stub in RemoteFileSourceTests.c and the index of FileIndexTests.c.

#define TEST_DELETE_ENTRY_COUNT 40 // NOTE: More than DELETE_MAX_JOB_COUNT.

typedef struct TestDelete
{
    FileDelete fileDelete;
    MemoryStack secondScratch; // NOTE: The first one is the remote's.
    f64 nowSeconds;
} TestDelete;

static TestDelete g_TestDelete;

static RemoteConnection testGetDeleteConnection(void)
{
    RemoteConnection connection =
    {
        .endpoint = Str8Lit("http://stub.example"),
    };
    return connection;
}

static Scratch testGetDeleteScratch(void)
{
    Scratch scratch =
    {
        .first = &g_TestFileIndexRemote.scratch,
        .second = &g_TestDelete.secondScratch,
    };
    return scratch;
}

// NOTE: Opens the folder with nothing selected. End with testEndDelete.
static void testBeginDelete(Str8 dirPath)
{
    memset(&g_TestDelete, 0, sizeof(g_TestDelete));
    g_TestDelete.secondScratch = mmStackReserve(Megabytes(16));
    testCreateFileIndex();
    fiOpenDir(&g_TestFileIndex, dirPath);
    testUpdateFileIndex();
}

static void testEndDelete(void)
{
    sysFreePages(g_TestDelete.secondScratch.memory);
    testFreeFileIndex();
}

static void testSelectEntries(u32 firstEntryIndex, u32 count)
{
    for (u32 i = 0; i < count; i += 1)
    {
        g_TestFileIndex.entries[firstEntryIndex + i].isSelected = 1;
    }
}

static void testStartDelete(void)
{
    Scratch scratch = testGetDeleteScratch();
    RemoteConnection connection = testGetDeleteConnection();
    delStart(&g_TestDelete.fileDelete, &g_TestFileIndex, scratch, &connection, Str8Lit("C:\\app\\dir-marker"));
}

// NOTE: The second scratch stack is emptied after it, as the app's is after every update: errors must not live there.
static b32 testUpdateDelete(void)
{
    Scratch scratch = testGetDeleteScratch();
    RemoteConnection connection = testGetDeleteConnection();
    g_TestDelete.nowSeconds += 1.0;
    b32 isFinished = delUpdate(&g_TestDelete.fileDelete, &g_TestFileIndex, scratch, &connection, g_TestDelete.nowSeconds);

    memset(g_TestDelete.secondScratch.memory, 0, g_TestDelete.secondScratch.used);
    MemoryStackMark emptyStack = {0};
    mmStackRewind(&g_TestDelete.secondScratch, emptyStack);
    return isFinished;
}

static void testFinishDelete(void)
{
    b32 isFinished = 0;
    for (u32 i = 0; i < 20 && !isFinished; i += 1)
    {
        isFinished = testUpdateDelete();
    }
    Expect(isFinished);
    Expect(!g_TestDelete.fileDelete.isRunning);
    ExpectEq(g_RcloneStub.runningDeleteCount, 0);
    Expect(!testUpdateDelete());
}

// NOTE: How many started deletes had the method and the text in their input.
static u32 testCountDeletes(const char* method, const char* text)
{
    u32 count = 0;
    for (u32 i = 0; i < g_RcloneStub.deleteCount; i += 1)
    {
        const TestStubDelete* started = &g_RcloneStub.deletes[i];
        count += !strcmp(started->method, method) && strstr(started->input, text) != 0;
    }
    return count;
}

Test(FileDeleteFile)
{
    testBeginDelete(Str8Lit("fake-bucket"));
    // NOTE: Entries: huge, many, sub, a&b.txt, B.txt, empty.txt.
    testSelectEntries(3, 2);
    testStartDelete();
    Expect(g_TestDelete.fileDelete.isRunning);
    testFinishDelete();

    ExpectEq(g_RcloneStub.deleteCount, 2);
    ExpectEq(testCountDeletes("operations/deletefile", "\"endpoint\": \"http://stub.example\""), 2);
    ExpectEq(testCountDeletes("operations/deletefile", "\"remote\": \"fake-bucket/a&b.txt\""), 1);
    ExpectEq(testCountDeletes("operations/deletefile", "\"remote\": \"fake-bucket/B.txt\""), 1);
    ExpectEq(testCountDeletes("operations/deletefile", "_root"), 0);
    ExpectEq(g_TestDelete.fileDelete.selectedCount, 2);
    ExpectEq(g_TestDelete.fileDelete.finishedCount, 2);
    ExpectEq(g_TestDelete.fileDelete.failedCount, 0);
    ExpectEq(g_TestDelete.fileDelete.error.size, 0);
    testEndDelete();
}

Test(FileDeleteFolder)
{
    testBeginDelete(Str8Lit("fake-bucket"));
    testSelectEntries(2, 1);
    testStartDelete();
    testFinishDelete();

    // NOTE: The path ends in "/": else rclone takes it for a file of that name when there is one.
    ExpectEq(g_RcloneStub.deleteCount, 1);
    ExpectEq(testCountDeletes("operations/delete", "\"_root\": \"fake-bucket/sub/\"}"), 1);
    ExpectEq(g_TestDelete.fileDelete.failedCount, 0);
    testEndDelete();
}

Test(FileDeleteNotFound)
{
    testBeginDelete(Str8Lit("fake-bucket"));
    g_RcloneStub.deleteError = "object not found";
    g_RcloneStub.failingDeleteInputText = "a&b.txt";
    testSelectEntries(3, 2);
    testStartDelete();
    testFinishDelete();

    ExpectEq(g_TestDelete.fileDelete.finishedCount, 2);
    ExpectEq(g_TestDelete.fileDelete.failedCount, 0);
    ExpectEq(g_TestDelete.fileDelete.error.size, 0);
    testEndDelete();
}

Test(FileDeleteErrors)
{
    testBeginDelete(Str8Lit("fake-bucket/huge"));
    // NOTE: file1.txt is the first entry; file1000.txt and others come next. More than run at once, so some start later.
    g_RcloneStub.deleteUnfinishedPollCount = 1;
    g_RcloneStub.deleteError = "AccessDenied: Access Denied";
    g_RcloneStub.failingDeleteInputText = "huge/file1.txt";
    testSelectEntries(0, TEST_DELETE_ENTRY_COUNT);
    testStartDelete();
    testUpdateDelete();
    ExpectEq(g_RcloneStub.runningDeleteCount, DELETE_MAX_JOB_COUNT);
    testFinishDelete();

    ExpectEq(g_RcloneStub.deleteCount, TEST_DELETE_ENTRY_COUNT);
    ExpectEq(g_TestDelete.fileDelete.selectedCount, TEST_DELETE_ENTRY_COUNT);
    ExpectEq(g_TestDelete.fileDelete.finishedCount, TEST_DELETE_ENTRY_COUNT);
    ExpectEq(g_TestDelete.fileDelete.failedCount, 1);
    Expect(str8Equals(g_TestDelete.fileDelete.error, Str8Lit("AccessDenied: Access Denied")));

    // NOTE: The next one starts clean.
    g_RcloneStub.deleteError = 0;
    testStartDelete();
    ExpectEq(g_TestDelete.fileDelete.failedCount, 0);
    ExpectEq(g_TestDelete.fileDelete.error.size, 0);
    g_RcloneStub.deleteCount = 0;
    testFinishDelete();
    ExpectEq(g_RcloneStub.deleteCount, TEST_DELETE_ENTRY_COUNT);
    testEndDelete();
}

// NOTE: rclone not answering: every start fails at once, and more are selected than there are job slots.
Test(FileDeleteFailedStarts)
{
    testBeginDelete(Str8Lit("fake-bucket/huge"));
    RcloneLibrary noLibrary = {0};
    rcInit(&g_TestFileIndexRemote.scratch, &noLibrary, Str8Lit(""));
    testSelectEntries(0, TEST_DELETE_ENTRY_COUNT);
    testStartDelete();
    testFinishDelete();

    ExpectEq(g_TestDelete.fileDelete.finishedCount, TEST_DELETE_ENTRY_COUNT);
    ExpectEq(g_TestDelete.fileDelete.failedCount, TEST_DELETE_ENTRY_COUNT);
    Expect(str8Equals(g_TestDelete.fileDelete.error, Str8Lit("rclone didn't start, see the log next to the exe")));
    testEndDelete();
}

// NOTE: rclone keeps at most 1000 stats groups and drops the oldest: a running transfer's progress would be lost.
Test(FileDeleteFreesStatsGroups)
{
    testBeginDelete(Str8Lit("fake-bucket/huge"));
    testSelectEntries(0, TEST_DELETE_ENTRY_COUNT);
    u32 groupCountBefore = g_RcloneStub.deletedStatsGroupCount;
    testStartDelete();
    testFinishDelete();

    ExpectEq(g_RcloneStub.deletedStatsGroupCount - groupCountBefore, TEST_DELETE_ENTRY_COUNT);
    testEndDelete();
}

// NOTE: The S3 key "fake-bucket//x.txt" is listed as the folder "fake-bucket/". rclone would trim that to the bucket.
Test(FileDeleteFolderWithoutName)
{
    testBeginDelete(Str8Lit("fake-bucket"));
    Scratch scratch = testGetDeleteScratch();
    RemoteConnection connection = testGetDeleteConnection();
    RemoteDeleteJob job = {0};
    remoteStartDeleteFolder(scratch, &connection, Str8Lit("fake-bucket/"), &job);

    ExpectEq(g_RcloneStub.deleteCount, 0);
    ExpectEq(job.id, 0);
    Expect(job.isFinished);
    Expect(str8Equals(job.error, Str8Lit("A folder without a name can't be deleted")));
    testEndDelete();
}

Test(FileDeleteCancels)
{
    testBeginDelete(Str8Lit("fake-bucket/huge"));
    g_RcloneStub.deleteUnfinishedPollCount = 100;
    testSelectEntries(0, TEST_DELETE_ENTRY_COUNT);
    testStartDelete();
    testUpdateDelete();
    ExpectEq(g_RcloneStub.runningDeleteCount, DELETE_MAX_JOB_COUNT);

    delCancel(&g_TestDelete.fileDelete, &g_TestFileIndexRemote.scratch);
    for (u32 i = 0; i < g_RcloneStub.deleteCount; i += 1)
    {
        Expect(g_RcloneStub.deletes[i].isStopped);
    }
    // NOTE: It waits until they have stopped.
    Expect(!testUpdateDelete());
    Expect(g_TestDelete.fileDelete.isRunning);
    testFinishDelete();

    ExpectEq(g_RcloneStub.deleteCount, DELETE_MAX_JOB_COUNT);
    ExpectEq(g_TestDelete.fileDelete.failedCount, 0);
    ExpectEq(g_TestDelete.fileDelete.error.size, 0);
    testEndDelete();
}

Test(FileDeleteUploadsDirMarkerFirst)
{
    testBeginDelete(Str8Lit("fake-bucket/many"));
    g_RcloneStub.copyUnfinishedPollCount = 2;
    testSelectEntries(0, 2);
    testStartDelete();
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    Expect(strstr(g_RcloneStub.lastCopyInput, "\"srcRemote\": \"dir-marker\""));
    Expect(strstr(g_RcloneStub.lastCopyInput, "\"dstRemote\": \"fake-bucket/many/.dir\""));

    for (u32 i = 0; i < 10 && g_RcloneStub.runningCopyCount; i += 1)
    {
        ExpectEq(g_RcloneStub.deleteCount, 0);
        Expect(!testUpdateDelete());
    }
    ExpectEq(g_RcloneStub.runningCopyCount, 0);
    testFinishDelete();
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    ExpectEq(g_RcloneStub.deleteCount, 2);
    ExpectEq(g_TestDelete.fileDelete.error.size, 0);
    testEndDelete();
}

Test(FileDeleteDirMarkerFails)
{
    testBeginDelete(Str8Lit("fake-bucket/many"));
    g_RcloneStub.copyError = "AccessDenied: Access Denied";
    testSelectEntries(0, 2);
    testStartDelete();
    testFinishDelete();
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    ExpectEq(g_RcloneStub.deleteCount, 0);
    ExpectEq(g_TestDelete.fileDelete.failedCount, 0);
    Expect(str8Equals(g_TestDelete.fileDelete.error, Str8Lit("AccessDenied: Access Denied")));

    // NOTE: The local file couldn't be written.
    Scratch scratch = testGetDeleteScratch();
    RemoteConnection connection = testGetDeleteConnection();
    delStart(&g_TestDelete.fileDelete, &g_TestFileIndex, scratch, &connection, Str8Lit(""));
    testFinishDelete();
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    ExpectEq(g_RcloneStub.deleteCount, 0);
    Expect(g_TestDelete.fileDelete.error.size != 0);
    testEndDelete();
}

Test(FileDeleteCancelsDirMarker)
{
    // NOTE: The second time the upload completes before it could stop.
    for (u32 i = 0; i < 2; i += 1)
    {
        testBeginDelete(Str8Lit("fake-bucket/many"));
        g_RcloneStub.copyUnfinishedPollCount = 100;
        g_RcloneStub.isStopTooLate = i == 1;
        testSelectEntries(0, 2);
        testStartDelete();
        Expect(!testUpdateDelete());
        delCancel(&g_TestDelete.fileDelete, &g_TestFileIndexRemote.scratch);
        testFinishDelete();
        ExpectEq(g_RcloneStub.runningCopyCount, 0);
        ExpectEq(g_RcloneStub.deleteCount, 0);
        ExpectEq(g_TestDelete.fileDelete.error.size, 0);
        testEndDelete();
    }
}

Test(FileDeleteNeedsDirMarker)
{
    testBeginDelete(Str8Lit("fake-bucket/many"));
    testSelectEntries(0, 1);
    Expect(!delNeedsDirMarker(&g_TestFileIndex));
    testStartDelete();
    testFinishDelete();
    ExpectEq(g_RcloneStub.copyJobCount, 0);
    testSelectEntries(1, 1);
    Expect(delNeedsDirMarker(&g_TestFileIndex));
    testEndDelete();

    // NOTE: It has a ".dir".
    testBeginDelete(Str8Lit("fake-bucket/sub"));
    testSelectEntries(0, 2);
    Expect(!delNeedsDirMarker(&g_TestFileIndex));
    testEndDelete();

    // NOTE: A bucket stays without one.
    testBeginDelete(Str8Lit("other-bucket"));
    testSelectEntries(0, 1);
    Expect(!g_TestFileIndex.hasDirMarker);
    Expect(!delNeedsDirMarker(&g_TestFileIndex));
    testEndDelete();

    // NOTE: The list is cut: files that aren't in it stay.
    testBeginDelete(Str8Lit("fake-bucket/huge"));
    testSelectEntries(0, g_TestFileIndex.entryCount);
    Expect(!g_TestFileIndex.hasDirMarker);
    Expect(!delNeedsDirMarker(&g_TestFileIndex));
    testEndDelete();
}

Test(FileDeleteCutsError)
{
    static FileDelete fileDelete;
    static u8 characters[DELETE_MAX_ERROR_SIZE + 1];
    memset(characters, 'a', sizeof(characters));
    Str8 euro = Str8Lit("\u20AC");
    memcpy(characters + DELETE_MAX_ERROR_SIZE - 2, euro.data, euro.size);
    Str8 tooLongError =
    {
        .data = characters,
        .size = sizeof(characters),
    };
    delKeepError(&fileDelete, tooLongError);
    ExpectEq(fileDelete.error.size, DELETE_MAX_ERROR_SIZE - 2);
}
