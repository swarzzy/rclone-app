// Transfer queue tests (Transfer.c), on the rclone stub in RemoteFileSourceTests.c.

typedef struct TestTransfers
{
    TransferManager queue;
    wchar_t* directory;
    Str32 sourcePath;
    wchar_t* pendingPath;
    wchar_t* donePath;
    wchar_t* failedPath;
    MemoryStack permanent;
    MemoryStack scratch;
    MemoryStack secondScratch;
    RemoteConnection connection;
    u32 longPath[XFER_MAX_PATHS_SIZE];
} TestTransfers;

// NOTE: Big: kept off the C stack.
static TestTransfers g_TestTransfers;

static TransferManager* testCreateTransfers(void)
{
    testUseRcloneStub();
    TestTransfers* transfers = &g_TestTransfers;
    transfers->scratch = mmStackReserve(Megabytes(1));
    transfers->secondScratch = mmStackReserve(Megabytes(1));
    Scratch scratch =
    {
        .first = &transfers->scratch,
        .second = &transfers->secondScratch,
    };
    transfers->permanent = mmStackReserve(Megabytes(256));
    char name[128];
    i32 length = stbsp_snprintf(name, sizeof(name), "test-transfers-%u-%llu\\", GetCurrentProcessId(), GetTickCount64());
    Str8 directory =
    {
        .data = (u8*)name,
        .size = (uptr)length,
    };
    MemoryStack* permanent = &transfers->permanent;
    transfers->directory = win32ToWide(permanent, directory, 0);
    Expect(CreateDirectoryW(transfers->directory, 0));
    Str8 pending = str8Concat(permanent, directory, Str8Lit("pending.jsonl"));
    Str8 done = str8Concat(permanent, directory, Str8Lit("done.jsonl"));
    Str8 failed = str8Concat(permanent, directory, Str8Lit("failed.jsonl"));
    transfers->sourcePath = utf8ToStr32(permanent, done);
    transfers->pendingPath = win32ToWide(permanent, pending, 0);
    transfers->donePath = win32ToWide(permanent, done, 0);
    transfers->failedPath = win32ToWide(permanent, failed, 0);
    Expect(xferCreate(&transfers->queue, scratch, permanent, directory, 0));
    Expect(!transfers->queue.done.entryCount && !transfers->queue.failed.entryCount);

    RemoteConnection connection =
    {
        .endpoint = Str32Lit("http://stub.example"),
        .region = Str32Lit("stub-region"),
    };
    transfers->connection = connection;
    return &transfers->queue;
}

static TransferUpdateResult testUpdateTransfers(f64 now)
{
    return xferUpdate(&g_TestTransfers.queue, &g_TestTransfers.connection, now);
}

static void testFreeTransfers(void)
{
    ExpectEq(g_TestTransfers.scratch.used, 0);
    ExpectEq(g_TestTransfers.secondScratch.used, 0);
    CloseHandle(g_TestTransfers.queue.db.done.handle);
    CloseHandle(g_TestTransfers.queue.db.failed.handle);
    CloseHandle(g_TestTransfers.queue.db.pending.handle);
    Expect(DeleteFileW(g_TestTransfers.pendingPath));
    Expect(DeleteFileW(g_TestTransfers.donePath));
    Expect(DeleteFileW(g_TestTransfers.failedPath));
    Expect(RemoveDirectoryW(g_TestTransfers.directory));
    sysFreePages(g_TestTransfers.permanent.memory);
    sysFreePages(g_TestTransfers.scratch.memory);
    sysFreePages(g_TestTransfers.secondScratch.memory);
}

static TransferRow testGetHistoryRow(TransferRing* history, u32 index)
{
    return xferGetHistoryRow(history, index, &g_TestTransfers.permanent);
}

static u32 testCountTransfers(TransferManager* queue, TransferState state)
{
    if (state == TransferState_Done)
    {
        return queue->done.entryCount;
    }
    u32 count = 0;
    for (u32 i = 0; i < xferGetRowCount(queue); i += 1)
    {
        count += xferGetRow(queue, i, &g_TestTransfers.permanent).state == state;
    }
    return count;
}

static TransferRow testGetTransferRow(TransferManager* queue, u32 index)
{
    if (index >= xferGetRowCount(queue))
    {
        index -= xferGetRowCount(queue);
        if (index < queue->failed.entryCount)
        {
            return testGetHistoryRow(&queue->failed, index);
        }
        return testGetHistoryRow(&queue->done, index - queue->failed.entryCount);
    }
    return xferGetRow(queue, index, &g_TestTransfers.permanent);
}

// NOTE: A one-byte-per-character path, ending in its digit so rows can be told apart.
static Str32 testMakeLongPath(uptr length, u32 digit)
{
    for (uptr i = 0; i < length; i += 1)
    {
        g_TestTransfers.longPath[i] = 'a';
    }
    g_TestTransfers.longPath[length - 1] = '0' + digit;
    Str32 path = {g_TestTransfers.longPath, length};
    return path;
}

Test(TransferQueueRunsFourAtATime)
{
    TransferManager* queue = testCreateTransfers();
    g_RcloneStub.copyUnfinishedPollCount = 2;
    for (u32 i = 0; i < 6; i += 1)
    {
        Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, Str32Lit("fake-bucket/a&b.txt"),
            Str32Lit("C:\\dl\\a&b.txt"), 100));
    }
    TransferUpdateResult result = testUpdateTransfers(1.0);
    Expect(result.isActive);
    ExpectEq(testCountTransfers(queue, TransferState_Running), 4);
    ExpectEq(testCountTransfers(queue, TransferState_Queued), 2);
    ExpectEq(g_RcloneStub.runningCopyCount, 4);
    // NOTE: The local side is its folder and its name.
    Expect(strstr(g_RcloneStub.lastCopyInput, "\"srcRemote\": \"fake-bucket/a&b.txt\", \"dstFs\": \"C:\\\\dl\\\\\", "
        "\"dstRemote\": \"a&b.txt\", \"_async\": true"));
    Expect(strstr(g_RcloneStub.lastCopyInput, "{\"srcFs\": {\"type\": \"s3\""));

    // NOTE: No poll before XFER_POLL_INTERVAL passed. Times are quarters, exact in f64.
    testUpdateTransfers(1.1);
    ExpectEq(testGetTransferRow(queue, 0).bytesDone, 0);
    testUpdateTransfers(1.25);
    ExpectEq(testGetTransferRow(queue, 0).bytesDone, TEST_STUB_COPY_STEP);
    testUpdateTransfers(1.5);
    ExpectEq(testGetTransferRow(queue, 0).bytesDone, 2 * TEST_STUB_COPY_STEP);
    testUpdateTransfers(1.75);
    ExpectEq(testCountTransfers(queue, TransferState_Done), 4);
    // NOTE: Rows: the 2 running, then the 4 done.
    TransferRow doneRow = testGetTransferRow(queue, 2);
    Expect(doneRow.state == TransferState_Done && doneRow.bytesDone == 100);
    ExpectEq(g_RcloneStub.deletedStatsCount, 4);
    // NOTE: The free slots start the queued ones on the same update.
    ExpectEq(testCountTransfers(queue, TransferState_Running), 2);
    f64 now = 1.75;
    for (u32 i = 0; i < 4 && result.isActive; i += 1)
    {
        now += 0.25;
        result = testUpdateTransfers(now);
    }
    Expect(!result.isActive && !result.didUploadsFinish);
    ExpectEq(testCountTransfers(queue, TransferState_Done), 6);
    ExpectEq(g_RcloneStub.runningCopyCount, 0);

    xferClearFinished(queue);
    ExpectEq(xferGetRowCount(queue), 0);
    testFreeTransfers();
}

Test(TransferQueueCancelError)
{
    TransferManager* queue = testCreateTransfers();
    g_RcloneStub.copyUnfinishedPollCount = 1;
    g_RcloneStub.copyError = "AccessDenied: Access Denied";
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Upload, Str32Lit("fake-bucket/sub/up.txt"),
        Str32Lit("C:\\src\\up.txt"), 50));
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Upload, Str32Lit("fake-bucket/sub/up2.txt"),
        Str32Lit("C:\\src\\up2.txt"), 50));
    testUpdateTransfers(1.0);
    Expect(strstr(g_RcloneStub.lastCopyInput, "{\"srcFs\": \"C:\\\\src\\\\\", \"srcRemote\": \"up2.txt\", \"dstFs\": {"));
    Expect(strstr(g_RcloneStub.lastCopyInput, "\"dstRemote\": \"fake-bucket/sub/up2.txt\""));
    i64 secondJobId = queue->active[1].jobId;
    TransferRow secondRow = testGetTransferRow(queue, 1);
    xferCancel(queue, &secondRow);
    secondRow = testGetTransferRow(queue, 1);
    ExpectEq(secondRow.state, TransferState_Canceled);
    ExpectEq(g_RcloneStub.stoppedJobId, secondJobId);
    // NOTE: Canceling a canceled transfer does nothing.
    xferCancel(queue, &secondRow);
    ExpectEq(queue->failed.entryCount, 1);
    ExpectEq(g_RcloneStub.stoppedJobId, secondJobId);

    TransferUpdateResult result = testUpdateTransfers(1.25);
    Expect(result.isActive);
    result = testUpdateTransfers(1.5);
    Expect(!result.isActive && !result.didUploadsFinish);
    // NOTE: Newest first.
    TransferRow failedRow = testGetTransferRow(queue, 0);
    Require(failedRow.state == TransferState_Failed);
    Expect(str32Equals(failedRow.error, Str32Lit("AccessDenied: Access Denied")));

    g_RcloneStub.copyError = 0;
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Upload, Str32Lit("bucket/a"), Str32Lit("C:\\a"), 1));
    RcloneLibrary none = {0};
    MemoryStack scratch = mmStackReserve(Kilobytes(64));
    rcInit(&scratch, &none, Str8Lit(""));
    sysFreePages(scratch.memory);
    testUpdateTransfers(2.5);
    failedRow = testGetTransferRow(queue, 0);
    Expect(failedRow.state == TransferState_Failed &&
        str32Equals(failedRow.error, Str32Lit("rclone didn't start, see the log next to the exe")));

    xferCancelAll(queue);
    xferClearFinished(queue);
    ExpectEq(xferGetRowCount(queue), 0);
    testFreeTransfers();
}

// NOTE: An upload that finished done still refreshes the folder when the last one is canceled or fails.
Test(TransferQueueReportsUploadsWhenLastIsCanceled)
{
    TransferManager* queue = testCreateTransfers();
    g_RcloneStub.copyUnfinishedPollCount = 1;
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Upload, Str32Lit("fake-bucket/a.txt"),
        Str32Lit("C:\\src\\a.txt"), 5));
    testUpdateTransfers(1.0);
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Upload, Str32Lit("fake-bucket/b.txt"),
        Str32Lit("C:\\src\\b.txt"), 5));
    testUpdateTransfers(1.25);
    TransferUpdateResult result = testUpdateTransfers(1.5);
    TransferRow runningRow = testGetTransferRow(queue, 0);
    Require(runningRow.state == TransferState_Running && testGetTransferRow(queue, 1).state == TransferState_Done);
    Expect(!result.didUploadsFinish);
    xferCancel(queue, &runningRow);
    result = testUpdateTransfers(1.75);
    Expect(!result.isActive && result.didUploadsFinish);
    result = testUpdateTransfers(2.0);
    Expect(!result.didUploadsFinish);
    testFreeTransfers();
}

Test(TransferQueueKeepsFullPaths)
{
    TransferManager* queue = testCreateTransfers();
    g_RcloneStub.copyUnfinishedPollCount = 5;
    Str32 localPath = Str32Lit("C:\\dl\\a.txt");
    uptr remoteLength = XFER_MAX_PATHS_SIZE - localPath.size;
    for (u32 i = 0; i < 6; i += 1)
    {
        Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, testMakeLongPath(remoteLength, i), localPath, 10));
    }
    testUpdateTransfers(1.0);
    ExpectEq(queue->pending.entryCount, 2);
    // NOTE: Started in the order added; the slots keep the whole path.
    TransferRow firstRow = testGetTransferRow(queue, 0);
    Expect(firstRow.remotePath.size == remoteLength && firstRow.remotePath.data[remoteLength - 1] == '0');
    Expect(str32Equals(firstRow.localPath, localPath));
    TransferRow pendingRow = testGetTransferRow(queue, 4);
    Expect(pendingRow.state == TransferState_Queued && pendingRow.remotePath.data[remoteLength - 1] == '4');

    xferCancel(queue, &pendingRow);
    pendingRow = testGetTransferRow(queue, 4);
    Expect(pendingRow.state == TransferState_Queued && pendingRow.remotePath.data[remoteLength - 1] == '5');
    xferCancel(queue, &pendingRow);
    TransferRow canceledRow = testGetTransferRow(queue, 4);
    ExpectEq(canceledRow.state, TransferState_Canceled);
    Expect(str32Equals(canceledRow.remotePath, pendingRow.remotePath));
    Expect(str32Equals(canceledRow.localPath, localPath));
    ExpectEq(queue->failed.entryCount, 2);

    xferCancelAll(queue);
    ExpectEq(queue->failed.entryCount, 6);
    ExpectEq(g_RcloneStub.runningCopyCount, 0);
    xferClearFinished(queue);
    ExpectEq(xferGetRowCount(queue), 0);
    testFreeTransfers();
}

// NOTE: The limit is for both paths together, in UTF-8 bytes. A refused transfer leaves no trace.
Test(TransferQueueRejectsTooLongPaths)
{
    TransferManager* queue = testCreateTransfers();
    Expect(!xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, testMakeLongPath(XFER_MAX_PATHS_SIZE - 3, 1), Str32Lit("C:\\a"), 10));
    ExpectEq(xferGetRowCount(queue), 0);
    ExpectEq(queue->db.pending.size, 0);
    Expect(!queue->hasPendingFileError);
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, testMakeLongPath(XFER_MAX_PATHS_SIZE - 4, 1), Str32Lit("C:\\a"), 10));

    // NOTE: A quarter of the characters fills the same space.
    ExpectEq(XFER_MAX_PATHS_SIZE % 4, 0);
    Str32 remotePath =
    {
        .data = g_TestTransfers.longPath,
        .size = XFER_MAX_PATHS_SIZE / 4 - 1,
    };
    for (uptr i = 0; i < remotePath.size; i += 1)
    {
        remotePath.data[i] = 0x1F600;
    }
    uptr pendingFileSize = queue->db.pending.size;
    Expect(!xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, remotePath, Str32Lit("C:\\ab"), 10));
    ExpectEq(xferGetRowCount(queue), 1);
    ExpectEq(queue->db.pending.size, pendingFileSize);
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, remotePath, Str32Lit("C:\\a"), 10));
    TransferRow row = testGetTransferRow(queue, 1);
    Expect(str32Equals(row.remotePath, remotePath));
    Expect(str32Equals(row.localPath, Str32Lit("C:\\a")));
    xferCancelAll(queue);
    testFreeTransfers();
}

static void testExpectRowPaths(TransferRow row, TransferState state, Str32 remotePath, Str32 localPath)
{
    ExpectEq(row.state, state);
    Expect(str32Equals(row.remotePath, remotePath));
    Expect(str32Equals(row.localPath, localPath));
}

static void testReloadPending(TransferManager* queue);

// NOTE: Characters of 2, 3 and 4 bytes.
Test(TransferQueueKeepsUnicodePaths)
{
    TransferManager* queue = testCreateTransfers();
    Str32 remotePath = Str32Lit("bucket/\u00e9\u20ac\U0001f600.txt");
    Str32 localPath = Str32Lit("C:\\\U0001f601\u20ac\\\u00e9.txt");
    g_RcloneStub.copyUnfinishedPollCount = 1;
    Require(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, remotePath, localPath, 10));
    testExpectRowPaths(testGetTransferRow(queue, 0), TransferState_Queued, remotePath, localPath);
    testReloadPending(queue);
    Require(xferGetRowCount(queue) == 1);
    testExpectRowPaths(testGetTransferRow(queue, 0), TransferState_Queued, remotePath, localPath);

    testUpdateTransfers(1.0);
    testExpectRowPaths(testGetTransferRow(queue, 0), TransferState_Running, remotePath, localPath);
    testUpdateTransfers(1.25);
    testUpdateTransfers(1.5);
    Require(queue->done.entryCount == 1);
    testExpectRowPaths(testGetHistoryRow(&queue->done, 0), TransferState_Done, remotePath, localPath);

    g_RcloneStub.copyError = "Denied \xe2\x82\xac";
    Require(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, remotePath, localPath, 10));
    testUpdateTransfers(2.0);
    testUpdateTransfers(2.25);
    testUpdateTransfers(2.5);
    g_RcloneStub.copyError = 0;
    for (u32 pass = 0; pass < 2; pass += 1)
    {
        Require(queue->failed.entryCount == 1);
        TransferRow failedRow = testGetHistoryRow(&queue->failed, 0);
        testExpectRowPaths(failedRow, TransferState_Failed, remotePath, localPath);
        Expect(str32Equals(failedRow.error, Str32Lit("Denied \u20ac")));
        Require(xferLoadHistory(queue, &queue->failed, Kilobytes(64)));
    }
    testFreeTransfers();
}

// NOTE: The error gets what the paths leave, and is never cut inside a character. The file keeps all of it.
Test(TransferHistoryCutsLongErrors)
{
    TransferManager* queue = testCreateTransfers();
    TransferRing* failed = &queue->failed;
    static u32 errorText[5000];
    for (u32 i = 0; i < ArrayCount(errorText); i += 1)
    {
        errorText[i] = 0x20AC;
    }
    TransferRow row =
    {
        .state = TransferState_Failed,
        .localPath = Str32Lit("C:\\a"),
        .error =
        {
            .data = errorText,
            .size = ArrayCount(errorText),
        },
    };
    // NOTE: Three path lengths in a row leave every remainder of a 3-byte character. The last fills the path limit.
    for (uptr remoteLength = XFER_MAX_PATHS_SIZE - row.localPath.size - 2;
        remoteLength <= XFER_MAX_PATHS_SIZE - row.localPath.size; remoteLength += 1)
    {
        row.remotePath = testMakeLongPath(remoteLength, 1);
        xferRecord(queue, row);
        for (u32 pass = 0; pass < 2; pass += 1)
        {
            TransferRow stored = testGetHistoryRow(failed, 0);
            testExpectRowPaths(stored, TransferState_Failed, row.remotePath, row.localPath);
            ExpectEq(stored.error.size, (XFER_RECORD_TEXT_SIZE - remoteLength - row.localPath.size) / 3);
            Require(stored.error.size && stored.error.size < row.error.size);
            row.error.size = stored.error.size;
            Expect(str32Equals(stored.error, row.error));
            row.error.size = ArrayCount(errorText);
            Require(xferLoadHistory(queue, failed, Kilobytes(64)));
        }
    }
    ExpectEq(failed->entryCount, 3);

    MemoryStack* scratch = queue->scratch.first;
    TransferReader reader = {0};
    Require(tdbBeginFailedRead(&queue->db, &reader, scratch, 1, Kilobytes(64)));
    Require(tdbNextLine(&reader));
    TransferRow saved = {0};
    Expect(tdbReadFailed(&reader, &saved));
    Expect(str32Equals(saved.error, row.error));
    MemoryStackMark empty = {0};
    mmStackRewind(scratch, empty);
    testFreeTransfers();
}

// NOTE: Files from before the limit can hold longer paths: the remote path goes first, the file isn't touched.
Test(TransferHistoryCutsLongPaths)
{
    TransferManager* queue = testCreateTransfers();
    TransferRing* failed = &queue->failed;
    static u32 longText[XFER_MAX_PATHS_SIZE + 1000];
    for (u32 i = 0; i < ArrayCount(longText); i += 1)
    {
        longText[i] = 'a';
    }
    Str32 remotePath =
    {
        .data = longText,
        .size = 2000,
    };
    Str32 localPath =
    {
        .data = longText,
        .size = 3000,
    };
    TransferRow row =
    {
        .state = TransferState_Failed,
        .remotePath = remotePath,
        .localPath = localPath,
        .error = Str32Lit("denied"),
    };
    Require(tdbAppendFailed(&queue->db, queue->scratch.first, &row).value);
    row.remotePath.size = ArrayCount(longText);
    Require(tdbAppendFailed(&queue->db, queue->scratch.first, &row).value);
    uptr fileSize = queue->db.failed.size;
    Require(xferLoadHistory(queue, failed, Kilobytes(64)));
    Require(failed->entryCount == 2);
    TransferRow loaded = testGetHistoryRow(failed, 1);
    ExpectEq(loaded.remotePath.size, 2000);
    ExpectEq(loaded.localPath.size, XFER_MAX_PATHS_SIZE - 2000);
    Expect(str32Equals(loaded.error, row.error));
    loaded = testGetHistoryRow(failed, 0);
    ExpectEq(loaded.remotePath.size, XFER_MAX_PATHS_SIZE);
    ExpectEq(loaded.localPath.size, 0);
    Expect(str32Equals(loaded.error, row.error));
    ExpectEq(queue->db.failed.size, fileSize);
    testFreeTransfers();
}

Test(TransferHistoryReload)
{
    TransferManager* queue = testCreateTransfers();
    TransferRing* done = &queue->done;
    TransferRing* failed = &queue->failed;
    Require(!done->hasFileError && !failed->hasFileError);
    Expect(xferLoadHistory(queue, done, 7));
    ExpectEq(done->entryCount, 0);

    TransferRow row =
    {
        .state = TransferState_Done,
        .direction = TransferDirection_Upload,
        .remotePath = Str32Lit("bucket/a\n\"\U0001f600"),
        .localPath = Str32Lit("C:\\file"),
    };
    for (u32 i = 0; i < XFER_DONE_SLOT_COUNT + 3; i += 1)
    {
        row.size = i;
        row.bytesDone = i;
        xferRecord(queue, row);
    }
    TransferDbId first = testGetHistoryRow(done, done->entryCount - 1).dbId;
    Require(first.value);
    ExpectEq(sizeof(TransferDbId), sizeof(uptr));
    for (u32 pass = 0; pass < 2; pass += 1)
    {
        Require(done->entryCount == XFER_DONE_SLOT_COUNT);
        for (u32 i = 0; i < done->entryCount; i += 1)
        {
            TransferRow loaded = testGetHistoryRow(done, i);
            ExpectEq(loaded.size, row.size - i);
            ExpectEq(loaded.bytesDone, loaded.size);
            ExpectEq(loaded.direction, row.direction);
            Expect(str32Equals(row.remotePath, loaded.remotePath));
            Expect(str32Equals(row.localPath, loaded.localPath));
        }
        Require(xferLoadHistory(queue, done, 127));
        ExpectEq(testGetHistoryRow(done, done->entryCount - 1).dbId.value, first.value);
    }

    row.state = TransferState_Failed;
    row.error = Str32Lit("error\n\\");
    row.bytesDone = 2;
    xferRecord(queue, row);
    Expect(sysAppendFile(&queue->db.failed, Str8Lit("{}\n[bad]\n{\"torn")));
    // NOTE: Reading the window must not change the file. The loader owns torn-line recovery.
    uptr before = queue->db.failed.size;
    uptr completeSize = before - Str8Lit("{\"torn").size;
    u8 memory[1024];
    MemoryStack stack = mmStackCreate(memory, sizeof(memory));
    JsonlWindow window = {0};
    Expect(jslGetWindow(&queue->db.failed, &stack, failed->capacity, 5, &window));
    ExpectEq(queue->db.failed.size, before);
    ExpectEq(window.completeSize, completeSize);
    LARGE_INTEGER diskSize;
    Expect(GetFileSizeEx(queue->db.failed.handle, &diskSize) && (uptr)diskSize.QuadPart == before);
    Require(xferLoadHistory(queue, failed, Kilobytes(64)));
    ExpectEq(queue->db.failed.size, completeSize);
    Require(failed->entryCount == 1);
    TransferRow loaded = testGetHistoryRow(failed, 0);
    ExpectEq(loaded.bytesDone, 2);
    Expect(str32Equals(loaded.error, row.error));
    row.state = TransferState_Canceled;
    xferRecord(queue, row);
    Require(xferLoadHistory(queue, failed, 3));
    Require(failed->entryCount == 2);
    ExpectEq(testGetHistoryRow(failed, 0).state, TransferState_Canceled);
    ExpectEq(testGetHistoryRow(failed, 1).state, TransferState_Failed);

    xferClearFinished(queue);
    ExpectEq(queue->db.done.size + queue->db.failed.size, 0);
    ExpectEq(done->entryCount + failed->entryCount, 0);
    LARGE_INTEGER size;
    Expect(GetFileSizeEx(queue->db.done.handle, &size) && !size.QuadPart);
    Expect(GetFileSizeEx(queue->db.failed.handle, &size) && !size.QuadPart);

    Expect(sysAppendFile(&queue->db.failed, Str8Lit("torn")));
    Require(xferLoadHistory(queue, failed, 1));
    ExpectEq(queue->db.failed.size, 0);
    testFreeTransfers();
}

Test(TransferHistoryDecodeMemory)
{
    TransferManager* queue = testCreateTransfers();
    TransferRing* done = &queue->done;
    Str8 line = Str8Lit("{\"direction\":\"upload\",\"remote\":\"bucket/a\",\"local\":\"C:\\\\file\",\"size\":3}\n");
    Require(sysAppendFile(&queue->db.done, line));
    Require(sysAppendFile(&queue->db.done, Str8Lit("torn")));

    // NOTE: Room for the shared reader, but no room for decoded text.
    uptr size = JSL_MAX_LINE_SIZE + JSL_CHUNK_SIZE;
    MemoryStack small = mmStackCreate(mmStackPush(&g_TestTransfers.permanent, size), size);
    queue->scratch.first = &small;
    Expect(!xferLoadHistory(queue, done, 8));
    ExpectEq(small.used, 0);
    ExpectEq(queue->db.done.size, line.size + 4);

    queue->scratch.first = &g_TestTransfers.scratch;
    Expect(xferLoadHistory(queue, done, 8));
    ExpectEq(done->entryCount, 1);
    testFreeTransfers();
}

Test(TransferHistoryLineLimit)
{
    TransferManager* queue = testCreateTransfers();
    TransferRing* done = &queue->done;
    u8* data = mmStackPush(&g_TestTransfers.permanent, JSL_MAX_LINE_SIZE + 1);
    Require(data);
    memset(data, ' ', JSL_MAX_LINE_SIZE + 1);
    Str8 row = Str8Lit("{\"direction\":\"upload\",\"remote\":\"bucket/a\",\"local\":\"a\",\"size\":3}");
    memcpy(data, row.data, row.size);
    data[JSL_MAX_LINE_SIZE - 1] = '\n';
    Str8 line =
    {
        .data = data,
        .size = JSL_MAX_LINE_SIZE,
    };
    Require(sysAppendFile(&queue->db.done, line));
    Expect(xferLoadHistory(queue, done, 127));
    ExpectEq(done->entryCount, 1);
    ExpectEq(queue->db.done.size, JSL_MAX_LINE_SIZE);

    data[JSL_MAX_LINE_SIZE - 1] = ' ';
    data[JSL_MAX_LINE_SIZE] = '\n';
    line.size += 1;
    Require(sysAppendFile(&queue->db.done, line));
    JsonlWindow window = {0};
    Expect(!jslGetWindow(&queue->db.done, queue->scratch.first, done->capacity, 127, &window));
    Expect(window.exceedsLimit);
    ExpectEq(queue->db.done.size, 2 * JSL_MAX_LINE_SIZE + 1);
    ExpectEq(queue->scratch.first->used, 0);

    Require(sysAppendFile(&queue->db.failed, Str8Lit("{}\n")));
    Expect(xferLoadHistory(queue, done, 127));
    Expect(done->wasClearedAsCorrupt);
    ExpectEq(queue->db.done.size, 0);
    ExpectEq(done->entryCount, 0);
    ExpectEq(queue->db.failed.size, 3);

    Require(sysAppendFile(&queue->db.done, row));
    Require(sysAppendFile(&queue->db.done, Str8Lit("\n")));
    Expect(xferLoadHistory(queue, done, 127));
    Expect(!done->wasClearedAsCorrupt);
    ExpectEq(done->entryCount, 1);

    // NOTE: No newline anywhere in this suffix. Stop scanning at the same limit.
    data[JSL_MAX_LINE_SIZE] = ' ';
    Require(sysAppendFile(&queue->db.done, line));
    Expect(xferLoadHistory(queue, done, 127));
    Expect(done->wasClearedAsCorrupt);
    ExpectEq(queue->db.done.size, 0);
    testFreeTransfers();
}

Test(TransferHistoryWindowLimit)
{
    TransferManager* queue = testCreateTransfers();
    SysFile* file = &queue->db.done;
    Require(sysAppendFile(file, Str8Lit("old\n123\n45\ncut")));

    // NOTE: Only the last two complete lines count against the window limit.
    u8 chunk[3];
    JsonlWindow exact = {0};
    Expect(jslFindWindow(*file, 2, chunk, sizeof(chunk), 7, &exact));
    ExpectEq(exact.offset, 4);
    ExpectEq(exact.completeSize, 11);

    JsonlWindow over = {0};
    Expect(!jslFindWindow(*file, 2, chunk, sizeof(chunk), 6, &over));
    Expect(over.exceedsLimit);
    ExpectEq(file->size, 14);
    testFreeTransfers();
}

Test(TransferHistoryOversizedAppend)
{
    TransferManager* queue = testCreateTransfers();
    TransferRing* failed = &queue->failed;
    // NOTE: Shorter than the limit in memory, longer after JSON escaping.
    uptr length = JSL_MAX_LINE_SIZE / JSON_ESCAPED_MAX + 1;
    u32* text = mmStackPush(&g_TestTransfers.permanent, length * sizeof(u32));
    Require(text);
    memset(text, 0, length * sizeof(u32));
    TransferRow row =
    {
        .state = TransferState_Failed,
        .remotePath = Str32Lit("bucket/a"),
        .localPath = Str32Lit("C:\\file"),
        .error =
        {
            .data = text,
            .size = length,
        },
    };
    xferRecord(queue, row);
    Expect(failed->hasFileError);
    ExpectEq(failed->entryCount, 1);
    ExpectEq(queue->db.failed.size, 0);
    testFreeTransfers();
}

static void testReloadPending(TransferManager* queue)
{
    queue->pending.entryCount = 0;
    queue->pending.visibleCount = 0;
    queue->pending.size = 0;
    queue->pending.uploadCount = 0;
    Str32 names[] = {Str32Lit("Other"), Str32Lit("Fake")};
    u32 selected = 0;
    Expect(xferLoadPending(queue, names, ArrayCount(names), &selected));
    ExpectEq(selected, queue->pending.entryCount ? 1 : 0);
}

Test(TransferPendingWindow)
{
    TransferManager* queue = testCreateTransfers();
    u32 count = XFER_PENDING_SLOT_COUNT + 8;
    for (u32 i = 0; i < count; i += 1)
    {
        Require(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, Str32Lit("bucket/a"), Str32Lit("C:\\a"), i));
    }
    ExpectEq(xferGetRowCount(queue), XFER_PENDING_SLOT_COUNT);
    testReloadPending(queue);
    ExpectEq(queue->pending.entryCount, count);
    ExpectEq(queue->pending.size, count * (count - 1) / 2);
    ExpectEq(xferGetRowCount(queue), XFER_PENDING_SLOT_COUNT);

    TransferRow middle = testGetTransferRow(queue, 17);
    xferCancel(queue, &middle);
    ExpectEq(testGetTransferRow(queue, 17).size, 18);
    ExpectEq(testGetTransferRow(queue, XFER_PENDING_SLOT_COUNT - 1).size, XFER_PENDING_SLOT_COUNT);

    g_RcloneStub.copyUnfinishedPollCount = 5;
    testUpdateTransfers(1.0);
    ExpectEq(queue->runningCount, 4);
    ExpectEq(testGetTransferRow(queue, 4).size, 4);
    ExpectEq(testGetTransferRow(queue, xferGetRowCount(queue) - 1).size, XFER_PENDING_SLOT_COUNT + 4);
    Require(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, Str32Lit("bucket/last"), Str32Lit("last"), count));
    xferCancelAll(queue);
    ExpectEq(queue->pending.entryCount, 0);
    ExpectEq(queue->pending.size, 0);
    ExpectEq(queue->runningCount, 0);
    Require(queue->failed.entryCount == XFER_FAILED_SLOT_COUNT);
    TransferRow last = testGetHistoryRow(&queue->failed, 0);
    ExpectEq(last.state, TransferState_Canceled);
    ExpectEq(last.size, count);
    testReloadPending(queue);
    ExpectEq(queue->db.pending.size, 0);
    ExpectEq(xferGetRowCount(queue), 0);
    testFreeTransfers();
}

// NOTE: Files from before the limit can hold longer paths. Load and refill must skip the same lines.
Test(TransferPendingSkipsTooLongPaths)
{
    TransferManager* queue = testCreateTransfers();
    TransferRow tooLong =
    {
        .direction = TransferDirection_Download,
        .remotePath = testMakeLongPath(XFER_MAX_PATHS_SIZE, 1),
        .localPath = Str32Lit("a"),
        .size = 1000,
    };
    PendingMetadata metadata =
    {
        .remoteName = Str32Lit("Fake"),
    };
    Require(tdbAppendPending(&queue->db, queue->scratch.first, &tooLong, metadata).value);
    for (u32 i = 0; i < XFER_PENDING_SLOT_COUNT; i += 1)
    {
        Require(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, Str32Lit("bucket/a"), Str32Lit("C:\\a"), 1));
    }
    Require(tdbAppendPending(&queue->db, queue->scratch.first, &tooLong, metadata).value);
    Require(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, Str32Lit("bucket/last"), Str32Lit("C:\\last"), 2));

    testReloadPending(queue);
    ExpectEq(queue->pending.entryCount, XFER_PENDING_SLOT_COUNT + 1);
    ExpectEq(queue->pending.size, XFER_PENDING_SLOT_COUNT + 2);
    ExpectEq(xferGetRowCount(queue), XFER_PENDING_SLOT_COUNT);

    TransferRow first = testGetTransferRow(queue, 0);
    xferCancel(queue, &first);
    Expect(!queue->hasPendingFileError);
    ExpectEq(queue->pending.entryCount, XFER_PENDING_SLOT_COUNT);
    Require(xferGetRowCount(queue) == XFER_PENDING_SLOT_COUNT);
    TransferRow last = testGetTransferRow(queue, XFER_PENDING_SLOT_COUNT - 1);
    Expect(str32Equals(last.remotePath, Str32Lit("bucket/last")));
    xferCancelAll(queue);
    Expect(!queue->hasPendingFileError);
    ExpectEq(queue->pending.entryCount, 0);
    testFreeTransfers();
}

Test(TransferPendingDecodeMemory)
{
    TransferManager* queue = testCreateTransfers();
    SysFile* file = &queue->db.pending;
    Str8 line = Str8Lit("{\"state\":\"PEND\",\"direction\":\"download\",\"remoteName\":\"Fake\","
        "\"remote\":\"bucket/a\",\"local\":\"a\",\"size\":3,\"mtime\":0}\ntorn");
    Require(sysAppendFile(file, line));

    // NOTE: Room for the scan buffers only. Failure to decode must preserve even the torn tail.
    uptr size = JSL_MAX_LINE_SIZE + JSL_CHUNK_SIZE;
    MemoryStack small = mmStackCreate(mmStackPush(&g_TestTransfers.permanent, size), size);
    queue->scratch.first = &small;
    u32 selected = 0;
    Expect(!xferLoadPending(queue, 0, 0, &selected));
    ExpectEq(small.used, 0);
    ExpectEq(file->size, line.size);
    ExpectEq(queue->failed.entryCount, 0);

    queue->scratch.first = &g_TestTransfers.scratch;
    testReloadPending(queue);
    Require(queue->pending.entryCount == 1);
    ExpectEq(file->size, line.size - 4);
    testFreeTransfers();
}

Test(TransferPendingReload)
{
    TransferManager* queue = testCreateTransfers();
    SysFile* file = &queue->db.pending;
    testReloadPending(queue);
    ExpectEq(file->size, 0);
    TransferDbId ids[6];
    uptr canceledOffset = 0;
    for (u32 i = 0; i < ArrayCount(ids); i += 1)
    {
        if (i == 3)
        {
            canceledOffset = file->size;
        }
        Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, Str32Lit("bucket/a"), Str32Lit("C:\\a"), i));
        ids[i] = testGetTransferRow(queue, i).dbId;
        Require(ids[i].value);
    }
    testReloadPending(queue);
    Require(queue->pending.entryCount == 6);
    for (u32 i = 0; i < ArrayCount(ids); i += 1)
    {
        TransferRow row = testGetTransferRow(queue, i);
        ExpectEq(row.dbId.value, ids[i].value);
        ExpectEq(row.size, i);
        Expect(str32Equals(row.localPath, Str32Lit("C:\\a")));
    }

    u8 before[1024];
    u8 after[1024];
    uptr size = file->size;
    Require(size <= sizeof(before));
    Require(sysReadAt(*file, 0, before, size));
    TransferRow canceled = testGetTransferRow(queue, 3);
    xferCancel(queue, &canceled);
    Require(sysReadAt(*file, 0, after, size));
    memcpy(before + canceledOffset + 10, "CANC", 4);
    ExpectEq(file->size, size);
    Expect(!memcmp(before, after, size));

    TransferDbId invalid = {0};
    Expect(!tdbSetState(&queue->db, invalid, TransferState_Done));
    invalid.value = UINT64_MAX;
    Expect(!tdbSetState(&queue->db, invalid, TransferState_Done));
    invalid.value = ids[1].value + 1;
    Expect(!tdbSetState(&queue->db, invalid, TransferState_Done));
    Expect(!tdbSetState(&queue->db, ids[1], TransferState_Running));
    Expect(tdbSetState(&queue->db, ids[1], TransferState_Done));
    Expect(tdbSetState(&queue->db, ids[2], TransferState_Failed));
    TransferRow done = testGetTransferRow(queue, 0);
    done.state = TransferState_Done;
    xferRecord(queue, done);
    Expect(sysAppendFile(file, Str8Lit("bad\n{\"state\":\"PEND\"")));
    testReloadPending(queue);
    ExpectEq(file->size, size + 4);
    Require(queue->pending.entryCount == 3);
    ExpectEq(testGetTransferRow(queue, 0).size, 0);
    ExpectEq(testGetTransferRow(queue, 1).size, 4);
    ExpectEq(testGetTransferRow(queue, 2).dbId.value, ids[5].value);
    xferCancelAll(queue);
    testReloadPending(queue);
    ExpectEq(file->size, 0);

    // NOTE: Start a valid entry just before the next read, after a malformed PEND.
    static u8 padding[JSL_CHUNK_SIZE - 8];
    Str8 prefix = Str8Lit("{\"state\":\"PEND\",");
    memcpy(padding, prefix.data, prefix.size);
    padding[sizeof(padding) - 1] = '\n';
    Str8 malformed =
    {
        .data = padding,
        .size = sizeof(padding),
    };
    Expect(sysAppendFile(file, malformed));
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, Str32Lit("bucket/a"), Str32Lit("a"), 1));
    testReloadPending(queue);
    Require(queue->pending.entryCount == 1);
    ExpectEq(testGetTransferRow(queue, 0).dbId.value, sizeof(padding) + 1);

    // NOTE: An oversized pending line must not clear other outstanding work.
    u8* data = mmStackPush(&g_TestTransfers.permanent, JSL_MAX_LINE_SIZE);
    Require(data);
    memset(data, ' ', JSL_MAX_LINE_SIZE);
    uptr validSize = file->size - sizeof(padding) - 1;
    Require(validSize < JSL_MAX_LINE_SIZE);
    Require(sysReadAt(*file, sizeof(padding), data, validSize));
    Str8 oversized =
    {
        .data = data,
        .size = JSL_MAX_LINE_SIZE,
    };
    Require(sysAppendFile(file, oversized));
    Require(sysAppendFile(file, Str8Lit("\n")));
    uptr nextOffset = file->size;
    Require(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, Str32Lit("bucket/b"), Str32Lit("b"), 2));
    testReloadPending(queue);
    Require(queue->pending.entryCount == 2);
    ExpectEq(testGetTransferRow(queue, 1).dbId.value, nextOffset + 1);
    testFreeTransfers();
}

Test(TransferPendingValidation)
{
    TransferManager* queue = testCreateTransfers();
    Expect(xferAdd(queue, Str32Lit("Gone"), TransferDirection_Download, Str32Lit("bucket/a"), Str32Lit("C:\\a"), 1));
    Str32 source = Str32Lit("missing\\absent.txt");
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Upload, Str32Lit("bucket/b"), source, 1));
    testReloadPending(queue);
    ExpectEq(queue->pending.entryCount, 0);
    Require(queue->failed.entryCount == 2);
    Expect(str32Equals(testGetHistoryRow(&queue->failed, 1).error, Str32Lit("Remote missing")));
    Expect(str32Equals(testGetHistoryRow(&queue->failed, 0).error, Str32Lit("Source changed")));

    source = g_TestTransfers.sourcePath;
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Upload, Str32Lit("bucket/c"), source, 0));
    Expect(xferAdd(queue, Str32Lit("Fake"), TransferDirection_Upload, Str32Lit("bucket/d"), source, 1));
    testReloadPending(queue);
    Require(queue->pending.entryCount == 1);
    ExpectEq(queue->failed.entryCount, 3);

    FILETIME time =
    {
        .dwHighDateTime = 12345678,
    };
    Require(SetFileTime(queue->db.done.handle, 0, 0, &time));
    testReloadPending(queue);
    ExpectEq(queue->pending.entryCount, 0);
    Require(queue->failed.entryCount == 4);
    Expect(str32Equals(testGetHistoryRow(&queue->failed, 0).error, Str32Lit("Source changed")));
    testFreeTransfers();
}

Test(TransferPendingWriteError)
{
    TransferManager* queue = testCreateTransfers();
    void* handle = queue->db.pending.handle;
    queue->db.pending.handle = 0;
    Expect(!xferAdd(queue, Str32Lit("Fake"), TransferDirection_Download, Str32Lit("bucket/a"), Str32Lit("a"), 1));
    Expect(queue->hasPendingFileError);
    ExpectEq(queue->pending.entryCount, 0);
    queue->db.pending.handle = handle;
    testFreeTransfers();
}
