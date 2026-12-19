// Transfer queue tests (Transfer.c), on the rclone stub in RemoteFileSourceTests.c.

typedef struct TestTransfers
{
    TransferQueue queue;
    MemoryStack scratch;
    RemoteConnection connection;
} TestTransfers;

// NOTE: Big: kept off the C stack.
static TestTransfers g_TestTransfers;

static TransferQueue* testCreateTransfers(void)
{
    testUseRcloneStub();
    TestTransfers* transfers = &g_TestTransfers;
    transfers->scratch = mmStackReserve(Megabytes(1));
    xferCreate(&transfers->queue, mmStackReserve(Megabytes(1)), &transfers->scratch);
    RemoteConnection connection =
    {
        .endpoint = Str32Lit("http://stub.example"),
        .region = Str32Lit("stub-region"),
    };
    transfers->connection = connection;
    return &transfers->queue;
}

static void testFreeTransfers(void)
{
    ExpectEq(g_TestTransfers.scratch.used, 0);
    sysFreePages(g_TestTransfers.scratch.memory);
    sysFreePages(g_TestTransfers.queue.textStack.memory);
}

static u32 testCountTransfers(TransferQueue* queue, TransferState state)
{
    u32 count = 0;
    for (u32 i = 0; i < queue->transferCount; i += 1)
    {
        count += queue->transfers[i].state == state;
    }
    return count;
}

Test(TransferQueueRunsFourAtATime)
{
    TransferQueue* queue = testCreateTransfers();
    g_RcloneStub.copyUnfinishedPollCount = 2;
    for (u32 i = 0; i < 6; i += 1)
    {
        Expect(xferAdd(queue, &g_TestTransfers.connection, TransferDirection_Download, Str32Lit("fake-bucket/a&b.txt"),
            Str32Lit("C:\\dl\\a&b.txt"), 100));
    }
    TransferUpdateResult result = xferUpdate(queue, 1.0);
    Expect(result.isActive);
    ExpectEq(testCountTransfers(queue, TransferState_Running), 4);
    ExpectEq(testCountTransfers(queue, TransferState_Queued), 2);
    ExpectEq(g_RcloneStub.runningCopyCount, 4);
    // NOTE: The local side is its folder and its name.
    Expect(strstr(g_RcloneStub.lastCopyInput, "\"srcRemote\": \"fake-bucket/a&b.txt\", \"dstFs\": \"C:\\\\dl\\\\\", "
        "\"dstRemote\": \"a&b.txt\", \"_async\": true"));
    Expect(strstr(g_RcloneStub.lastCopyInput, "{\"srcFs\": {\"type\": \"s3\""));

    // NOTE: No poll before XFER_POLL_INTERVAL passed. Times are quarters, exact in f64.
    xferUpdate(queue, 1.1);
    ExpectEq(queue->transfers[0].bytesDone, 0);
    xferUpdate(queue, 1.25);
    ExpectEq(queue->transfers[0].bytesDone, TEST_STUB_COPY_STEP);
    xferUpdate(queue, 1.5);
    ExpectEq(queue->transfers[0].bytesDone, 2 * TEST_STUB_COPY_STEP);
    xferUpdate(queue, 1.75);
    ExpectEq(testCountTransfers(queue, TransferState_Done), 4);
    ExpectEq(queue->transfers[0].bytesDone, 100);
    ExpectEq(g_RcloneStub.deletedStatsCount, 4);
    // NOTE: The free slots start the queued ones on the same update.
    ExpectEq(testCountTransfers(queue, TransferState_Running), 2);
    f64 now = 1.75;
    for (u32 i = 0; i < 4 && result.isActive; i += 1)
    {
        now += 0.25;
        result = xferUpdate(queue, now);
    }
    Expect(!result.isActive && !result.didUploadsFinish);
    ExpectEq(testCountTransfers(queue, TransferState_Done), 6);
    ExpectEq(g_RcloneStub.runningCopyCount, 0);

    xferClearFinished(queue);
    ExpectEq(queue->transferCount, 0);
    ExpectEq(queue->textStack.used, queue->textStart.used);
    testFreeTransfers();
}

Test(TransferQueueCancelErrorRetry)
{
    TransferQueue* queue = testCreateTransfers();
    g_RcloneStub.copyUnfinishedPollCount = 1;
    g_RcloneStub.copyError = "AccessDenied: Access Denied";
    Expect(xferAdd(queue, &g_TestTransfers.connection, TransferDirection_Upload, Str32Lit("fake-bucket/sub/up.txt"),
        Str32Lit("C:\\src\\up.txt"), 50));
    Expect(xferAdd(queue, &g_TestTransfers.connection, TransferDirection_Upload, Str32Lit("fake-bucket/sub/up2.txt"),
        Str32Lit("C:\\src\\up2.txt"), 50));
    xferUpdate(queue, 1.0);
    Expect(strstr(g_RcloneStub.lastCopyInput, "{\"srcFs\": \"C:\\\\src\\\\\", \"srcRemote\": \"up2.txt\", \"dstFs\": {"));
    Expect(strstr(g_RcloneStub.lastCopyInput, "\"dstRemote\": \"fake-bucket/sub/up2.txt\""));
    i64 secondJobId = queue->transfers[1].jobId;
    xferCancel(queue, 1);
    ExpectEq(queue->transfers[1].state, TransferState_Canceled);
    ExpectEq(g_RcloneStub.stoppedJobId, secondJobId);
    // NOTE: Canceling a canceled transfer does nothing.
    xferCancel(queue, 1);
    ExpectEq(g_RcloneStub.stoppedJobId, secondJobId);

    TransferUpdateResult result = xferUpdate(queue, 1.25);
    Expect(result.isActive);
    result = xferUpdate(queue, 1.5);
    Expect(!result.isActive && !result.didUploadsFinish);
    Require(queue->transfers[0].state == TransferState_Failed);
    Expect(str32Equals(queue->transfers[0].error, Str32Lit("AccessDenied: Access Denied")));

    g_RcloneStub.copyError = 0;
    xferRetry(queue, 0);
    ExpectEq(queue->transfers[0].state, TransferState_Queued);
    ExpectEq(queue->transfers[0].error.size, 0);
    result = xferUpdate(queue, 1.75);
    ExpectEq(queue->transfers[0].state, TransferState_Running);
    result = xferUpdate(queue, 2.0);
    Expect(!result.didUploadsFinish);
    result = xferUpdate(queue, 2.25);
    Expect(!result.isActive && result.didUploadsFinish);
    ExpectEq(queue->transfers[0].state, TransferState_Done);

    // NOTE: A failed start fails the transfer: rclone not answering.
    xferRetry(queue, 1);
    RcloneLibrary none = {0};
    MemoryStack scratch = mmStackReserve(Kilobytes(64));
    rcInit(&scratch, &none, Str8Lit(""));
    sysFreePages(scratch.memory);
    xferUpdate(queue, 2.5);
    Expect(queue->transfers[1].state == TransferState_Failed &&
        str32Equals(queue->transfers[1].error, Str32Lit("rclone didn't start, see the log next to the exe")));

    xferCancelAll(queue);
    xferClearFinished(queue);
    ExpectEq(queue->transferCount, 0);
    testFreeTransfers();
}

// NOTE: An upload that finished done still refreshes the folder when the last one is canceled or fails.
Test(TransferQueueReportsUploadsWhenLastIsCanceled)
{
    TransferQueue* queue = testCreateTransfers();
    g_RcloneStub.copyUnfinishedPollCount = 1;
    Expect(xferAdd(queue, &g_TestTransfers.connection, TransferDirection_Upload, Str32Lit("fake-bucket/a.txt"),
        Str32Lit("C:\\src\\a.txt"), 5));
    xferUpdate(queue, 1.0);
    Expect(xferAdd(queue, &g_TestTransfers.connection, TransferDirection_Upload, Str32Lit("fake-bucket/b.txt"),
        Str32Lit("C:\\src\\b.txt"), 5));
    xferUpdate(queue, 1.25);
    TransferUpdateResult result = xferUpdate(queue, 1.5);
    Require(queue->transfers[0].state == TransferState_Done && queue->transfers[1].state == TransferState_Running);
    Expect(!result.didUploadsFinish);
    xferCancel(queue, 1);
    result = xferUpdate(queue, 1.75);
    Expect(!result.isActive && result.didUploadsFinish);
    result = xferUpdate(queue, 2.0);
    Expect(!result.didUploadsFinish);
    testFreeTransfers();
}
