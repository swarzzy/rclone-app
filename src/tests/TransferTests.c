// Transfer file and slot tests (TransferDb.c, TransferManager.c), on real files in the working directory.

#define MM_SCOPE_NAME "TransferTests"

typedef enum TestTransferFile
{
    TestTransferFile_Pending,
    TestTransferFile_Done,
    TestTransferFile_Failed,
    TestTransferFile_Count
} TestTransferFile;

static const Str8 g_TestTransferPaths[TestTransferFile_Count] =
{
    [TestTransferFile_Pending] = {.data = (u8*)"test-pending.jsonl", .size = sizeof("test-pending.jsonl") - 1},
    [TestTransferFile_Done] = {.data = (u8*)"test-done.jsonl", .size = sizeof("test-done.jsonl") - 1},
    [TestTransferFile_Failed] = {.data = (u8*)"test-failed.jsonl", .size = sizeof("test-failed.jsonl") - 1},
};

#define TEST_UPLOAD_FILE "test-upload.bin" // NOTE: What testBeginCheckedUpload uploads.

typedef struct TestTransfers
{
    MemoryStack scratch;
    MemoryStack secondScratch;
    TransferDb db;
    TransferManager manager;
    TransferRecord record;
    TransferRecord latest[XFER_SLOT_COUNT];
} TestTransfers;

static const RemoteVersion g_TestNoVersion = {0};

// NOTE: Big: kept off the C stack.
static TestTransfers g_TestTransfers;

static b32 testOpenTransferFiles(void)
{
    return tdbOpen(&g_TestTransfers.db, &g_TestTransfers.scratch, g_TestTransferPaths[TestTransferFile_Pending],
        g_TestTransferPaths[TestTransferFile_Done], g_TestTransferPaths[TestTransferFile_Failed]);
}

static void testCloseTransferFiles(void)
{
    sysCloseFile(&g_TestTransfers.db.pending);
    sysCloseFile(&g_TestTransfers.db.done);
    sysCloseFile(&g_TestTransfers.db.failed);
}

static b32 testWriteTransferFile(TestTransferFile file, Str8 content)
{
    SysFile handle = sysOpenFile(&g_TestTransfers.scratch, g_TestTransferPaths[file]);
    b32 isAppended = sysAppendFile(&handle, content);
    sysCloseFile(&handle);
    return isAppended;
}

static void testDeleteTransferFiles(void)
{
    for (u32 i = 0; i < TestTransferFile_Count; i += 1)
    {
        DeleteFileA((char*)g_TestTransferPaths[i].data);
    }
    DeleteFileA(TEST_UPLOAD_FILE);
}

// NOTE: Starts without files, an empty database and an empty manager. End with testEndTransfers.
static void testBeginTransfers(void)
{
    memset(&g_TestTransfers, 0, sizeof(g_TestTransfers));
    g_TestTransfers.scratch = mmStackReserve(Megabytes(16));
    g_TestTransfers.secondScratch = mmStackReserve(Megabytes(16));
    testUseRcloneStub();
    testDeleteTransferFiles();
}

static void testEndTransfers(void)
{
    testCloseTransferFiles();
    ExpectEq(g_TestTransfers.scratch.used, 0);
    ExpectEq(g_TestTransfers.secondScratch.used, 0);
    sysFreePages(g_TestTransfers.scratch.memory);
    sysFreePages(g_TestTransfers.secondScratch.memory);
    testDeleteTransferFiles();
}

static b32 testReadNext(void)
{
    return tdbReadNextPending(&g_TestTransfers.db, &g_TestTransfers.scratch, &g_TestTransfers.record);
}

static b32 testAppendNumbered(u32 number)
{
    u32 path[] = {'b', '/', 'f', '0' + number / 100, '0' + number / 10 % 10, '0' + number % 10};
    Str32 remotePath =
    {
        .data = path,
        .size = ArrayCount(path),
    };
    return tdbAppendPending(&g_TestTransfers.db, &g_TestTransfers.scratch, TransferDirection_Download,
        RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), remotePath, Str32Lit("C:\\f"), number, 0);
}

static b32 testStr8Is(Str8 value, Str8 expected)
{
    return value.size == expected.size && !memcmp(value.data, expected.data, value.size);
}

static b32 testRecordIs(const TransferRecord* record, TransferDirection direction, Str8 remotePath, Str8 localPath, uptr size)
{
    return record->direction == direction && testStr8Is(tdbGetRemoteName(record), Str8Lit("Home")) &&
        testStr8Is(tdbGetRemotePath(record), remotePath) &&
        testStr8Is(tdbGetLocalPath(record), localPath) && record->size == size;
}

Test(TransferDbPending)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    Expect(!testReadNext());

    Expect(tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), Str32Lit("bucket/a \"1\".txt"), Str32Lit("C:\\a.txt"), 5, 0));
    Expect(tdbAppendPending(db, scratch, TransferDirection_Download, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), Str32Lit("bucket/\u0444\U0001f600"), Str32Lit("D:\\\u0444"), 5000000000, 0));
    Expect(testReadNext());
    Expect(testRecordIs(&g_TestTransfers.record, TransferDirection_Upload, Str8Lit("bucket/a \"1\".txt"), Str8Lit("C:\\a.txt"), 5));
    Expect(testReadNext());
    Expect(testRecordIs(&g_TestTransfers.record, TransferDirection_Download, Str8Lit("bucket/\u0444\U0001f600"), Str8Lit("D:\\\u0444"), 5000000000));
    Expect(!testReadNext());

    // NOTE: Appending continues after everything was read, and a new run starts from the first line again.
    Expect(testAppendNumbered(7));
    Expect(testReadNext());
    ExpectEq(g_TestTransfers.record.size, 7);
    testCloseTransferFiles();
    Expect(testOpenTransferFiles());
    Expect(testReadNext());
    ExpectEq(g_TestTransfers.record.size, 5);
    Expect(!db->hasReadError && !db->hasWriteError);
    testEndTransfers();
}

Test(TransferDbPathLimit)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());

    // NOTE: Control characters take the most room in JSON: the longest line there is must still read back.
    static u32 characters[TDB_RECORD_TEXT_SIZE];
    for (u32 i = 0; i < ArrayCount(characters); i += 1)
    {
        characters[i] = 1;
    }
    Str32 longPath =
    {
        .data = characters,
        .size = TDB_RECORD_TEXT_SIZE - 1,
    };
    Expect(tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), longPath, Str32Lit("a"), UINT32_MAX, 0));
    Expect(testReadNext());
    ExpectEq(g_TestTransfers.record.remotePathSize, TDB_RECORD_TEXT_SIZE - 1);
    ExpectEq(g_TestTransfers.record.text[TDB_RECORD_TEXT_SIZE - 1], 'a');

    uptr size = db->pending.size;
    longPath.size += 1;
    Expect(!tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), longPath, Str32Lit("a"), 0, 0));
    Expect(!tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), Str32Lit(""), Str32Lit("a"), 0, 0));
    Expect(!tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), Str32Lit("a"), Str32Lit(""), 0, 0));
    Expect(!tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit(""), Str32Lit("a"), Str32Lit("a"), 0, 0));
    ExpectEq(db->pending.size, size);
    testEndTransfers();
}

Test(TransferDbRemoteName)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    Str32 path = Str32Lit("a");
    Expect(tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("0123456789abcdef"), path, path, 0, 0));
    Expect(tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home 1"), path, path, 0, 0));
    Expect(!tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("0123456789abcdefg"), path, path, 0, 0));
    Expect(!tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("D\u043eм"), path, path, 0, 0));

    // NOTE: The second one is shorter: nothing of the first one's name is left.
    Expect(testReadNext());
    Expect(testStr8Is(tdbGetRemoteName(&g_TestTransfers.record), Str8Lit("0123456789abcdef")));
    Expect(testReadNext());
    Expect(testStr8Is(tdbGetRemoteName(&g_TestTransfers.record), Str8Lit("Home 1")));
    Expect(!testReadNext());
    testEndTransfers();
}

Test(TransferDbDamagedLines)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    // NOTE: Skipped lines: not JSON, a missing field, an unknown direction or existing, an empty line. The last line is
    // half-written.
    Str8 content = Str8Lit("garbage\n"
                           "{\"isFinished\":0,\"direction\":\"upload\",\"existing\":\"overwrite\",\"remoteName\":\"Home\",\"remote\":\"b/x\",\"local\":\"x\"}\n"
                           "{\"isFinished\":0,\"direction\":\"sideways\",\"existing\":\"overwrite\",\"remoteName\":\"Home\",\"remote\":\"b/x\",\"local\":\"x\",\"size\":1,\"s3Size\":0,\"s3UploadTime\":0,\"localModifiedTime\":0,\"error\":\"\"}\n"
                           "{\"isFinished\":0,\"direction\":\"upload\",\"existing\":\"ask\",\"remoteName\":\"Home\",\"remote\":\"b/x\",\"local\":\"x\",\"size\":1,\"s3Size\":0,\"s3UploadTime\":0,\"localModifiedTime\":0,\"error\":\"\"}\n"
                           "\n"
                           "{\"isFinished\":1,\"direction\":\"upload\",\"existing\":\"overwrite\",\"remoteName\":\"Home\",\"remote\":\"b/x\",\"local\":\"x\",\"size\":2,\"s3Size\":0,\"s3UploadTime\":0,\"localModifiedTime\":0,\"error\":\"\"}\n"
                           "{\"isFinished\":0,\"direction\":\"upload\",\"existing\":\"overwrite\",\"remoteName\":\"Home\",\"remote\":\"b/x\",\"local\":\"x\",\"size\":3,\"s3Size\":0,\"s3UploadTime\":0,\"localModifiedTime\":0,\"error\":\"\"}\n");
    Str8 halfLine = Str8Lit("{\"isFinished\":0,\"dir");
    Str8 damagedContent = str8Concat(&g_TestTransfers.scratch, content, halfLine);
    Expect(testWriteTransferFile(TestTransferFile_Pending, damagedContent));
    MemoryStackMark empty = {0};
    mmStackRewind(&g_TestTransfers.scratch, empty);

    Expect(testOpenTransferFiles());
    ExpectEq(db->pending.size, content.size);
    Expect(testAppendNumbered(4));
    Expect(testReadNext());
    ExpectEq(g_TestTransfers.record.size, 3);
    Expect(db->hasReadError);
    Expect(testReadNext());
    ExpectEq(g_TestTransfers.record.size, 4);
    Expect(!testReadNext());
    testEndTransfers();
}

Test(TransferDbForeignFile)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    // NOTE: No line is this long, so the file isn't ours: it stays as it is, and the other two still work.
    static u8 foreignBytes[TDB_MAX_LINE_SIZE + 1];
    memset(foreignBytes, 'x', sizeof(foreignBytes));
    Str8 content =
    {
        .data = foreignBytes,
        .size = sizeof(foreignBytes),
    };
    Expect(testWriteTransferFile(TestTransferFile_Done, content));
    Expect(!testOpenTransferFiles());
    Expect(testAppendNumbered(1));
    Expect(testAppendNumbered(2));
    Expect(testReadNext());
    tdbAppendDone(db, scratch, &g_TestTransfers.record);
    Expect(db->hasWriteError);
    Expect(testReadNext());
    db->hasWriteError = 0;
    tdbAppendFailed(db, scratch, &g_TestTransfers.record, Str32Lit("denied"));
    Expect(!db->hasWriteError);
    ExpectEq(tdbReadLatestDone(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 0);
    ExpectEq(tdbReadLatestFailed(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 1);

    // NOTE: The one that couldn't be saved runs again after a restart.
    testCloseTransferFiles();
    Expect(!testOpenTransferFiles());
    Expect(testReadNext());
    ExpectEq(g_TestTransfers.record.size, 1);
    Expect(!testReadNext());
    WIN32_FILE_ATTRIBUTE_DATA attributes;
    Expect(GetFileAttributesExA((char*)g_TestTransferPaths[TestTransferFile_Done].data, GetFileExInfoStandard, &attributes));
    ExpectEq(attributes.nFileSizeLow, sizeof(foreignBytes));
    testEndTransfers();
}

Test(TransferDbLatest)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    TransferRecord* latest = g_TestTransfers.latest;
    Expect(testOpenTransferFiles());
    ExpectEq(tdbReadLatestDone(db, scratch, latest, XFER_SLOT_COUNT), 0);
    for (u32 i = 0; i < 5; i += 1)
    {
        Expect(testAppendNumbered(i));
        Expect(testReadNext());
        if (i == 1)
        {
            tdbAppendFailed(db, scratch, &g_TestTransfers.record, Str32Lit("denied"));
        }
        else
        {
            tdbAppendDone(db, scratch, &g_TestTransfers.record);
        }
    }
    ExpectEq(tdbReadLatestDone(db, scratch, latest, XFER_SLOT_COUNT), 4);
    Expect(testRecordIs(&latest[0], TransferDirection_Download, Str8Lit("b/f004"), Str8Lit("C:\\f"), 4));
    ExpectEq(latest[3].size, 0);
    ExpectEq(tdbReadLatestDone(db, scratch, latest, 2), 2);
    ExpectEq(latest[1].size, 3);
    ExpectEq(tdbReadLatestFailed(db, scratch, latest, XFER_SLOT_COUNT), 1);
    ExpectEq(latest[0].size, 1);
    Expect(!db->hasReadError);

    // NOTE: Long lines: only those entirely in the end of the file count, and a cut first line isn't an error.
    static u32 characters[4000];
    for (u32 i = 0; i < ArrayCount(characters); i += 1)
    {
        characters[i] = 'x';
    }
    Str32 longPath =
    {
        .data = characters,
        .size = ArrayCount(characters),
    };
    uptr lineSize = 0;
    for (u32 i = 0; i < 100; i += 1)
    {
        Expect(tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
            Str32Lit("Home"), longPath, Str32Lit("a"), 100 + i, 0));
        Expect(testReadNext());
        uptr sizeBefore = db->done.size;
        tdbAppendDone(db, scratch, &g_TestTransfers.record);
        lineSize = db->done.size - sizeBefore;
    }
    u32 count = tdbReadLatestDone(db, scratch, latest, XFER_SLOT_COUNT);
    ExpectEq(count, TDB_LATEST_READ_SIZE / lineSize);
    ExpectEq(latest[0].size, 199);
    ExpectEq(latest[count - 1].size, 200 - count);
    Expect(!db->hasReadError);
    testEndTransfers();
}

Test(TransferDbLatestSkipsMalformed)
{
    testBeginTransfers();
    Expect(testWriteTransferFile(TestTransferFile_Failed,
        Str8Lit("{\"isFinished\":1,\"direction\":\"download\",\"existing\":\"overwrite\",\"remoteName\":\"Home\",\"remote\":\"b/x\",\"local\":\"x\",\"size\":1,\"s3Size\":0,\"s3UploadTime\":0,\"localModifiedTime\":0,\"error\":\"\"}\n"
                "garbage\n"
                "{\"isFinished\":1,\"direction\":\"download\",\"existing\":\"overwrite\",\"remoteName\":\"Home\",\"remote\":\"b/x\",\"local\":\"x\",\"size\":2,\"s3Size\":0,\"s3UploadTime\":0,\"localModifiedTime\":0,\"error\":\"\"}\n")));
    Expect(testOpenTransferFiles());
    ExpectEq(tdbReadLatestFailed(&g_TestTransfers.db, &g_TestTransfers.scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 2);
    ExpectEq(g_TestTransfers.latest[0].size, 2);
    ExpectEq(g_TestTransfers.latest[1].size, 1);
    Expect(g_TestTransfers.db.hasReadError);
    testEndTransfers();
}

static TransferUpdateResult testUpdateTransfers(f64 nowSeconds)
{
    TransferRemote remotes[] =
    {
        {
            .name = Str32Lit("Work"),
            .connection =
            {
                .endpoint = Str32Lit("work-host"),
            },
        },
        {
            .name = Str32Lit("Home"),
            .connection =
            {
                .endpoint = Str32Lit("home-host"),
                .region = Str32Lit("home-region"),
                .accessKeyId = Str32Lit("home-id"),
                .secret = Str32Lit("home-key"),
            },
        },
    };
    Scratch scratch =
    {
        .first = &g_TestTransfers.scratch,
        .second = &g_TestTransfers.secondScratch,
    };
    return xferUpdate(&g_TestTransfers.manager, &g_TestTransfers.db, scratch, remotes, ArrayCount(remotes), nowSeconds);
}

// NOTE: Times are fractions of a power of two: exact in f64. Quarters of a second are longer than XFER_POLL_INTERVAL_SECONDS.
Test(TransferManagerCopies)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    Expect(!testUpdateTransfers(1.0).isActive);

    g_RcloneStub.copyUnfinishedPollCount = 1;
    Expect(tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), Str32Lit("bucket/sub/up.txt"), Str32Lit("C:\\src\\up.txt"), 1, 0));
    Expect(tdbAppendPending(db, scratch, TransferDirection_Download, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), Str32Lit("bucket/a.txt"), Str32Lit("C:\\dl\\b.txt"), 2, 0));
    Expect(testUpdateTransfers(2.0).isActive);
    ExpectEq(manager->usedSlotCount, 2);
    // NOTE: The upload is checked first.
    ExpectEq(g_RcloneStub.copyJobCount, 0);
    testUpdateTransfers(2.125);
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    Expect(strstr(g_RcloneStub.lastCopyInput, "{\"srcFs\": \":local,encoding=Raw:C:\\\\src\\\\\", \"srcRemote\": \"up.txt\", \"dstFs\": {"));
    Expect(strstr(g_RcloneStub.lastCopyInput, "\"dstRemote\": \"bucket/sub/up.txt\""));
    Expect(strstr(g_RcloneStub.lastCopyInput, "home-host") && strstr(g_RcloneStub.lastCopyInput, "home-region"));
    Expect(strstr(g_RcloneStub.lastCopyInput, "home-id") && strstr(g_RcloneStub.lastCopyInput, "home-key"));

    // NOTE: No poll before XFER_POLL_INTERVAL_SECONDS passed.
    testUpdateTransfers(2.15625);
    ExpectEq(g_RcloneStub.copyPollsLeft[0], 1);
    Expect(!testUpdateTransfers(2.25).didUploadsFinish);
    ExpectEq(manager->usedSlotCount, 2);

    // NOTE: The upload is done: reported once, and the download starts on the same update.
    Expect(testUpdateTransfers(2.5).didUploadsFinish);
    ExpectEq(manager->usedSlotCount, 1);
    ExpectEq(g_RcloneStub.copyJobCount, 2);
    Expect(strstr(g_RcloneStub.lastCopyInput, "{\"srcFs\": {\"type\": \"s3\""));
    Expect(strstr(g_RcloneStub.lastCopyInput, "\"srcRemote\": \"bucket/a.txt\", \"dstFs\": \":local,encoding=Raw:C:\\\\dl\\\\\", \"dstRemote\": \"b.txt\""));
    Expect(!testUpdateTransfers(2.75).didUploadsFinish);
    TransferUpdateResult result = testUpdateTransfers(3.0);
    Expect(!result.isActive && !result.didUploadsFinish);
    ExpectEq(g_RcloneStub.deletedStatsCount, 2);
    ExpectEq(tdbReadLatestDone(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 2);
    ExpectEq(tdbReadLatestFailed(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 0);
    testEndTransfers();
}

Test(TransferManagerFails)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    g_RcloneStub.copyError = "AccessDenied: Access Denied";
    Expect(testAppendNumbered(1));
    testUpdateTransfers(1.0);
    TransferUpdateResult result = testUpdateTransfers(1.25);
    Expect(!result.isActive && !result.didUploadsFinish);
    ExpectEq(tdbReadLatestFailed(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 1);

    // NOTE: A remote that is gone fails before rclone is asked, and the next transfer runs.
    g_RcloneStub.copyError = 0;
    Expect(tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Gone"), Str32Lit("b/f"), Str32Lit("C:\\f"), 2, 0));
    Expect(testAppendNumbered(3));
    Expect(testUpdateTransfers(2.0).isActive);
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    Expect(testUpdateTransfers(2.25).isActive);
    ExpectEq(g_RcloneStub.copyJobCount, 2);
    Expect(!testUpdateTransfers(2.5).isActive);
    ExpectEq(tdbReadLatestFailed(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 2);
    ExpectEq(g_TestTransfers.latest[0].size, 2);
    ExpectEq(tdbReadLatestDone(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 1);
    testEndTransfers();
}

Test(TransferManagerProgress)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    Expect(testOpenTransferFiles());
    g_RcloneStub.copyUnfinishedPollCount = 3;
    Expect(testAppendNumbered(25));
    Expect(testAppendNumbered(26));
    testUpdateTransfers(1.0);
    ExpectEq(manager->bytesDone, 0);
    testUpdateTransfers(1.25);
    ExpectEq(manager->bytesDone, TEST_STUB_COPY_STEP);
    ExpectEq(manager->bytesPerSecond, 1536);
    testUpdateTransfers(1.5);
    // NOTE: rclone says 30 of 25 bytes: as after a retry.
    testUpdateTransfers(1.75);
    ExpectEq(manager->bytesDone, 25);
    // NOTE: The next one starts over.
    testUpdateTransfers(2.0);
    ExpectEq(manager->usedSlotCount, 1);
    Expect(!manager->bytesDone && !manager->bytesPerSecond);
    testEndTransfers();
}

// NOTE: Reopens the files as a new run and expects this many transfers left.
static void testExpectPendingAfterRestart(u32 count)
{
    testCloseTransferFiles();
    Expect(testOpenTransferFiles());
    for (u32 i = 0; i < count; i += 1)
    {
        Expect(testReadNext());
    }
    Expect(!testReadNext());
    Expect(!g_TestTransfers.db.hasReadError && !g_TestTransfers.db.hasWriteError);
}

static void testExpectFinishedCounts(u32 doneCount, u32 failedCount)
{
    ExpectEq(tdbReadLatestDone(&g_TestTransfers.db, &g_TestTransfers.scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), doneCount);
    ExpectEq(tdbReadLatestFailed(&g_TestTransfers.db, &g_TestTransfers.scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), failedCount);
}

Test(TransferManagerCancelsRunning)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    g_RcloneStub.copyUnfinishedPollCount = 5;
    Expect(testAppendNumbered(1));
    Expect(testAppendNumbered(2));
    testUpdateTransfers(1.0);

    // NOTE: It keeps its slot until rclone stopped it. Canceling it twice stops it once.
    xferCancel(manager, db, scratch, 0);
    ExpectEq(g_RcloneStub.stoppedJobId, g_RcloneStub.copyJobIds[0]);
    g_RcloneStub.stoppedJobId = 0;
    xferCancel(manager, db, scratch, 0);
    ExpectEq(g_RcloneStub.stoppedJobId, 0);
    testUpdateTransfers(1.25);
    Expect(manager->isCanceling);
    ExpectEq(manager->usedSlotCount, 2);
    testUpdateTransfers(1.5);
    Expect(!manager->isCanceling);
    ExpectEq(manager->usedSlotCount, 1);
    ExpectEq(manager->slots[manager->firstSlot].size, 2);
    ExpectEq(g_RcloneStub.copyJobCount, 2);
    ExpectEq(g_RcloneStub.deletedStatsCount, 1);
    testExpectFinishedCounts(0, 0);

    // NOTE: This one completes before rclone could stop it.
    g_RcloneStub.isStopTooLate = 1;
    xferCancel(manager, db, scratch, 0);
    testUpdateTransfers(1.75);
    Expect(!testUpdateTransfers(2.0).isActive);
    testExpectFinishedCounts(1, 0);
    testExpectPendingAfterRestart(0);
    testEndTransfers();
}

Test(TransferManagerCancelsWaiting)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    Expect(testOpenTransferFiles());
    // NOTE: The slots are used past the buffer's end, and the last transfer has none yet.
    manager->firstSlot = XFER_SLOT_COUNT - 2;
    for (u32 i = 0; i <= XFER_SLOT_COUNT; i += 1)
    {
        Expect(testAppendNumbered(i));
    }
    g_RcloneStub.copyUnfinishedPollCount = 5;
    testUpdateTransfers(1.0);
    xferCancel(manager, &g_TestTransfers.db, &g_TestTransfers.scratch, 1);
    ExpectEq(manager->usedSlotCount, XFER_SLOT_COUNT - 1);
    testUpdateTransfers(1.0);
    ExpectEq(manager->usedSlotCount, XFER_SLOT_COUNT);
    ExpectEq(xferGetSlot(manager, 0)->size, 0);
    for (u32 i = 1; i < XFER_SLOT_COUNT; i += 1)
    {
        ExpectEq(xferGetSlot(manager, i)->size, i + 1);
    }
    ExpectEq(g_RcloneStub.stoppedJobId, 0);
    testExpectFinishedCounts(0, 0);
    testExpectPendingAfterRestart(XFER_SLOT_COUNT);
    testEndTransfers();
}

Test(TransferManagerCancelsAll)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    // NOTE: Nothing to cancel.
    xferCancelAll(manager, db, scratch);
    for (u32 i = 0; i < XFER_SLOT_COUNT + 10; i += 1)
    {
        Expect(testAppendNumbered(i));
    }
    testUpdateTransfers(1.0);
    testUpdateTransfers(1.25);
    ExpectEq(manager->usedSlotCount, XFER_SLOT_COUNT);
    g_RcloneStub.copyUnfinishedPollCount = 5;
    xferCancelAll(manager, db, scratch);
    ExpectEq(manager->usedSlotCount, 1);
    ExpectEq(db->pending.size, 0);

    // NOTE: One added after it runs once the canceled one stopped.
    Expect(testAppendNumbered(500));
    testUpdateTransfers(1.5);
    ExpectEq(manager->usedSlotCount, 2);
    testUpdateTransfers(1.75);
    ExpectEq(manager->usedSlotCount, 1);
    ExpectEq(manager->slots[manager->firstSlot].size, 500);
    ExpectEq(g_RcloneStub.copyJobCount, 3);
    testExpectFinishedCounts(1, 0);
    testExpectPendingAfterRestart(1);
    ExpectEq(g_TestTransfers.record.size, 500);
    testEndTransfers();
}

Test(TransferManagerCancelAllTooLate)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    Expect(testOpenTransferFiles());
    g_RcloneStub.copyUnfinishedPollCount = 5;
    g_RcloneStub.isStopTooLate = 1;
    Expect(testAppendNumbered(1));
    testUpdateTransfers(1.0);
    xferCancelAll(manager, &g_TestTransfers.db, &g_TestTransfers.scratch);

    // NOTE: The new one's line starts where the canceled one's did. That one being done must not mark it finished.
    Expect(testAppendNumbered(2));
    testUpdateTransfers(1.25);
    testUpdateTransfers(1.5);
    ExpectEq(manager->slots[manager->firstSlot].size, 2);
    testExpectFinishedCounts(1, 0);
    testExpectPendingAfterRestart(1);
    ExpectEq(g_TestTransfers.record.size, 2);
    testEndTransfers();
}

static b32 testFailNumbered(u32 number)
{
    b32 isAdded = testAppendNumbered(number);
    if (isAdded)
    {
        isAdded = testReadNext();
        tdbAppendFailed(&g_TestTransfers.db, &g_TestTransfers.scratch, &g_TestTransfers.record, Str32Lit("denied"));
    }
    return isAdded;
}

Test(TransferDbErrorText)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    TransferRecord* latest = g_TestTransfers.latest;
    Expect(testOpenTransferFiles());
    Expect(testAppendNumbered(1));
    Expect(testReadNext());
    tdbAppendFailed(db, scratch, &g_TestTransfers.record, Str32Lit("can't read \"\u0444\""));
    ExpectEq(tdbReadLatestFailed(db, scratch, latest, XFER_SLOT_COUNT), 1);
    Expect(testStr8Is(tdbGetError(&latest[0]), Str8Lit("can't read \"\u0444\"")));

    // NOTE: The paths leave 3 bytes: the second 2-byte character doesn't fit.
    static u32 characters[TDB_RECORD_TEXT_SIZE];
    for (u32 i = 0; i < ArrayCount(characters); i += 1)
    {
        characters[i] = 'a';
    }
    Str32 longPath =
    {
        .data = characters,
        .size = TDB_RECORD_TEXT_SIZE - 4,
    };
    Expect(tdbAppendPending(db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, g_TestNoVersion,
        Str32Lit("Home"), longPath, Str32Lit("b"), 2, 0));
    Expect(testReadNext());
    ExpectEq(g_TestTransfers.record.errorSize, 0);
    tdbAppendFailed(db, scratch, &g_TestTransfers.record, Str32Lit("\u0444\u0444"));
    ExpectEq(tdbReadLatestFailed(db, scratch, latest, XFER_SLOT_COUNT), 2);
    Expect(testStr8Is(tdbGetError(&latest[0]), Str8Lit("\u0444")));
    Expect(testStr8Is(tdbGetLocalPath(&latest[0]), Str8Lit("b")));
    Expect(!db->hasReadError && !db->hasWriteError);
    testEndTransfers();
}

Test(TransferDbRetry)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    TransferRecord* record = &g_TestTransfers.record;
    Expect(testOpenTransferFiles());
    for (u32 i = 1; i <= 3; i += 1)
    {
        Expect(testFailNumbered(i));
    }

    // NOTE: Oldest first. Taking out the second leaves the others, also after a restart.
    tdbRestartFailed(db);
    Expect(tdbReadNextFailed(db, scratch, record));
    ExpectEq(record->size, 1);
    Expect(tdbReadNextFailed(db, scratch, record));
    ExpectEq(record->size, 2);
    ExpectEq(tdbReadLatestFailed(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 3);
    ExpectEq(g_TestTransfers.latest[1].size, 2);
    Expect(g_TestTransfers.latest[1].id == record->id);
    u32 changeCount = db->failedChangeCount;
    tdbRemoveFailed(db, g_TestTransfers.latest[1].id);
    Expect(db->failedChangeCount != changeCount);
    tdbTrimFailed(db, scratch);
    testExpectPendingAfterRestart(0);
    testExpectFinishedCounts(0, 2);
    tdbRestartFailed(db);
    Expect(tdbReadNextFailed(db, scratch, record));
    ExpectEq(record->size, 1);
    tdbRemoveFailed(db, record->id);
    Expect(tdbReadNextFailed(db, scratch, record));
    ExpectEq(record->size, 3);
    tdbRemoveFailed(db, record->id);
    Expect(!tdbReadNextFailed(db, scratch, record));

    // NOTE: None is left: the file is emptied.
    Expect(db->failed.size);
    tdbTrimFailed(db, scratch);
    ExpectEq(db->failed.size, 0);
    Expect(!db->hasReadError && !db->hasWriteError);
    testEndTransfers();
}

Test(TransferManagerRetry)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    TransferRecord* latest = g_TestTransfers.latest;
    Expect(testOpenTransferFiles());
    g_RcloneStub.copyError = "AccessDenied: Access Denied";
    Expect(testAppendNumbered(1));
    testUpdateTransfers(1.0);
    testUpdateTransfers(1.25);
    ExpectEq(tdbReadLatestFailed(db, scratch, latest, XFER_SLOT_COUNT), 1);
    Expect(testStr8Is(tdbGetError(&latest[0]), Str8Lit("AccessDenied: Access Denied")));

    // NOTE: Without its remote it fails again, with the new error.
    tdbRemoveFailed(db, latest[0].id);
    testExpectFinishedCounts(0, 0);
    Expect(testAppendNumbered(1));
    Scratch scratchPair =
    {
        .first = &g_TestTransfers.scratch,
        .second = &g_TestTransfers.secondScratch,
    };
    xferUpdate(manager, db, scratchPair, 0, 0, 1.5);
    ExpectEq(tdbReadLatestFailed(db, scratch, latest, XFER_SLOT_COUNT), 1);
    Expect(testStr8Is(tdbGetError(&latest[0]), Str8Lit("its remote was removed or renamed")));

    g_RcloneStub.copyError = 0;
    tdbRemoveFailed(db, latest[0].id);
    Expect(testAppendNumbered(1));
    testUpdateTransfers(1.75);
    testUpdateTransfers(2.0);
    testExpectFinishedCounts(1, 0);
    testExpectPendingAfterRestart(0);
    testEndTransfers();
}

Test(TransferDbClear)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    for (u32 i = 0; i < 4; i += 1)
    {
        Expect(testAppendNumbered(i));
        Expect(testReadNext());
        if (i < 2)
        {
            tdbAppendDone(db, scratch, &g_TestTransfers.record);
        }
        else
        {
            tdbAppendFailed(db, scratch, &g_TestTransfers.record, Str32Lit("denied"));
        }
    }

    // NOTE: The change counts tell the UI when to read again.
    u32 doneChangeCount = db->doneChangeCount;
    u32 failedChangeCount = db->failedChangeCount;
    ExpectEq(doneChangeCount, 2);
    ExpectEq(failedChangeCount, 2);
    tdbClearDone(db);
    Expect(db->doneChangeCount != doneChangeCount && db->failedChangeCount == failedChangeCount);
    testExpectFinishedCounts(0, 2);
    tdbClearFailed(db);
    Expect(db->failedChangeCount != failedChangeCount);
    testExpectFinishedCounts(0, 0);

    Expect(testAppendNumbered(7));
    Expect(testReadNext());
    tdbAppendFailed(db, scratch, &g_TestTransfers.record, Str32Lit("denied"));
    testExpectFinishedCounts(0, 1);
    ExpectEq(g_TestTransfers.latest[0].size, 7);
    testExpectPendingAfterRestart(0);
    testExpectFinishedCounts(0, 1);
    testEndTransfers();
}

Test(TransferManagerWraps)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    u32 transferCount = XFER_SLOT_COUNT + 10;
    for (u32 i = 0; i < transferCount; i += 1)
    {
        Expect(testAppendNumbered(i));
    }

    // NOTE: One finishes per update. The buffer stays full while the file has more, and the order holds past its end.
    f64 nowSeconds = 0.0;
    Expect(testUpdateTransfers(nowSeconds).isActive);
    for (u32 i = 0; i < transferCount; i += 1)
    {
        u32 remainingCount = transferCount - i;
        ExpectEq(manager->usedSlotCount, remainingCount < XFER_SLOT_COUNT ? remainingCount : XFER_SLOT_COUNT);
        ExpectEq(manager->slots[manager->firstSlot].size, i);
        ExpectEq(manager->slots[(manager->firstSlot + manager->usedSlotCount - 1) % XFER_SLOT_COUNT].size, i + manager->usedSlotCount - 1);
        nowSeconds += 0.25;
        ExpectEq(testUpdateTransfers(nowSeconds).isActive, i + 1 < transferCount);
    }

    ExpectEq(tdbReadLatestDone(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), XFER_SLOT_COUNT);
    ExpectEq(tdbReadLatestFailed(db, scratch, g_TestTransfers.latest, XFER_SLOT_COUNT), 0);
    Expect(!db->hasReadError && !db->hasWriteError);
    testEndTransfers();
}

Test(TransferManagerRestart)
{
    testBeginTransfers();
    Expect(testOpenTransferFiles());
    for (u32 i = 0; i < 3; i += 1)
    {
        Expect(testAppendNumbered(i));
    }
    testUpdateTransfers(0.0);
    testUpdateTransfers(0.25);

    // NOTE: A new run: the finished one stays finished, the interrupted one starts over.
    testCloseTransferFiles();
    memset(&g_TestTransfers.manager, 0, sizeof(g_TestTransfers.manager));
    Expect(testOpenTransferFiles());
    Expect(testUpdateTransfers(0.0).isActive);
    ExpectEq(g_TestTransfers.manager.usedSlotCount, 2);
    ExpectEq(g_TestTransfers.manager.slots[0].size, 1);
    // NOTE: Marking a line finished keeps it valid.
    Expect(!g_TestTransfers.db.hasReadError);
    testEndTransfers();
}

Test(TransferManagerExisting)
{
    testBeginTransfers();
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    static const char* const EXPECTED_ENDS[RemoteExisting_Count] =
    {
        [RemoteExisting_Overwrite] = "\"ConnectTimeout\": \"10s\", \"IgnoreTimes\": true}}",
        [RemoteExisting_Skip] = "\"ConnectTimeout\": \"10s\", \"IgnoreExisting\": true}}",
        [RemoteExisting_Fail] = "\"ConnectTimeout\": \"10s\", \"Immutable\": true}}",
    };
    for (u32 i = 0; i < 2 * RemoteExisting_Count; i += 1)
    {
        TransferDirection direction = i < RemoteExisting_Count ? TransferDirection_Upload : TransferDirection_Download;
        Expect(tdbAppendPending(db, scratch, direction, i % RemoteExisting_Count, g_TestNoVersion,
            Str32Lit("Home"), Str32Lit("b/f"), Str32Lit("C:\\f"), i, 0));
    }

    // NOTE: The answers are in the file: a new run still has them.
    testCloseTransferFiles();
    Expect(testOpenTransferFiles());
    f64 nowSeconds = 0.0;
    for (u32 i = 0; i < 2 * RemoteExisting_Count; i += 1)
    {
        for (u32 j = 0; j < 2 && g_RcloneStub.copyJobCount == i; j += 1)
        {
            testUpdateTransfers(nowSeconds);
            nowSeconds += 0.25;
        }
        ExpectEq(g_RcloneStub.copyJobCount, i + 1);
        Expect(strstr(g_RcloneStub.lastCopyInput, EXPECTED_ENDS[i % RemoteExisting_Count]));
    }
    testEndTransfers();
}

#define TEST_LOCAL_TIME_100NS 17000000001234567 // NOTE: Unix time in 100 ns: 2023-11-14 22:13:20.1234567 UTC.

// NOTE: One upload of a 4-byte file, modified at TEST_LOCAL_TIME_100NS, that may replace replacedVersion, while S3 answers
// statItem.
static void testBeginCheckedUpload(RemoteVersion replacedVersion, const char* statItem)
{
    testBeginTransfers();
    MemoryStack* scratch = &g_TestTransfers.scratch;
    MemoryStackMark mark = mmStackGetMark(scratch);
    char fullPath[MAX_PATH];
    Str8 localPathUtf8 =
    {
        .data = (u8*)fullPath,
        .size = GetFullPathNameA(TEST_UPLOAD_FILE, sizeof(fullPath), fullPath, 0),
    };
    Str32 localPath = utf8ToStr32(scratch, localPathUtf8);
    testWriteLocalFile(scratch, Str8Lit(TEST_UPLOAD_FILE), 4, TEST_LOCAL_TIME_100NS);
    g_RcloneStub.statItem = statItem;
    Expect(testOpenTransferFiles());
    Expect(tdbAppendPending(&g_TestTransfers.db, scratch, TransferDirection_Upload, RemoteExisting_Overwrite, replacedVersion,
        Str32Lit("Home"), Str32Lit("bucket/up.bin"), localPath, 4, TEST_LOCAL_TIME_100NS));
    mmStackRewind(scratch, mark);
    // NOTE: Both versions are in the file: a new run still has them.
    testCloseTransferFiles();
    Expect(testOpenTransferFiles());
}

// NOTE: S3's file: 5 bytes uploaded at 1765000000, or the local file itself, uploaded later.
#define TEST_STAT_OLD "{\"Size\": 5, \"IsDir\": false, \"Metadata\": {\"btime\": \"2025-12-06T05:46:40Z\"}}"
#define TEST_STAT_LOCAL "{\"Size\": 4, \"IsDir\": false, \"Metadata\": {\"btime\": \"2025-12-06T05:46:41Z\", \"mtime\": \"2023-11-14T14:13:20.1234567-08:00\"}}"
#define TEST_CHANGED_ERROR "The file in S3 was changed by someone else"

Test(TransferManagerChecksUploads)
{
    typedef struct Case
    {
        RemoteVersion replacedVersion;
        const char* statItem;
        b32 isSent;
        const char* error; // NOTE: 0 when it ends in done.
    } Case;
    RemoteVersion noVersion = {0};
    RemoteVersion oldVersion =
    {
        .size = 5,
        .uploadTimeSeconds = 1765000000,
    };
    RemoteVersion otherSizeVersion =
    {
        .size = 6,
        .uploadTimeSeconds = 1765000000,
    };
    RemoteVersion otherTimeVersion =
    {
        .size = 5,
        .uploadTimeSeconds = 1764999999,
    };
    RemoteVersion localVersion =
    {
        .size = 4,
        .uploadTimeSeconds = 1765000001,
    };
    const Case cases[] =
    {
        {noVersion, "null", 1, 0},
        {oldVersion, TEST_STAT_OLD, 1, 0},
        {oldVersion, "null", 1, 0}, // NOTE: Deleted meanwhile.
        {noVersion, TEST_STAT_OLD, 0, TEST_CHANGED_ERROR},
        {otherSizeVersion, TEST_STAT_OLD, 0, TEST_CHANGED_ERROR},
        {otherTimeVersion, TEST_STAT_OLD, 0, TEST_CHANGED_ERROR},
        {noVersion, TEST_STAT_LOCAL, 0, 0},
        {oldVersion, TEST_STAT_LOCAL, 0, 0},
        // NOTE: Chosen although it looks the same, as a VeraCrypt container does: sent.
        {localVersion, TEST_STAT_LOCAL, 1, 0},
        // NOTE: The local file but for its size, or for 100 ns.
        {noVersion, "{\"Size\": 5, \"Metadata\": {\"btime\": \"2025-12-06T05:46:41Z\", \"mtime\": \"2023-11-14T22:13:20.1234567Z\"}}", 0, TEST_CHANGED_ERROR},
        {noVersion, "{\"Size\": 4, \"Metadata\": {\"btime\": \"2025-12-06T05:46:41Z\", \"mtime\": \"2023-11-14T22:13:20.1234568Z\"}}", 0, TEST_CHANGED_ERROR},
        // NOTE: Another program's file: no modified time.
        {noVersion, "{\"Size\": 4, \"Metadata\": {\"btime\": \"2025-12-06T05:46:41Z\"}}", 0, TEST_CHANGED_ERROR},
        {noVersion, "{\"Size\": 4, \"Metadata\": {}}", 0, "S3 doesn't say when the file was uploaded"},
    };
    for (u32 i = 0; i < ArrayCount(cases); i += 1)
    {
        testBeginCheckedUpload(cases[i].replacedVersion, cases[i].statItem);
        testUpdateTransfers(1.0);
        Expect(strstr(g_RcloneStub.lastStatInput, "\"remote\": \"bucket/up.bin\""));
        testUpdateTransfers(1.25);
        ExpectEq(g_RcloneStub.copyJobCount, cases[i].isSent ? 1 : 0);
        Expect(!testUpdateTransfers(1.5).isActive);
        testExpectFinishedCounts(!cases[i].error, cases[i].error != 0);
        if (cases[i].isSent)
        {
            Expect(strstr(g_RcloneStub.lastCopyInput, "\"IgnoreTimes\": true"));
        }
        if (cases[i].error)
        {
            Str8 error = tdbGetError(&g_TestTransfers.latest[0]);
            ExpectEq(error.size, strlen(cases[i].error));
            Expect(!memcmp(error.data, cases[i].error, error.size));
        }
        testEndTransfers();
    }
}

Test(TransferManagerChecksLocalFile)
{
    typedef struct Case
    {
        u32 size;
        i64 modifiedTime100ns; // NOTE: 0: deleted.
        const char* statItem;
    } Case;
    const Case cases[] =
    {
        {4, TEST_LOCAL_TIME_100NS + 1, "null"},
        {5, TEST_LOCAL_TIME_100NS, "null"},
        {0, 0, "null"},
        // NOTE: S3 has the version that was chosen: sent just as the app closed.
        {4, TEST_LOCAL_TIME_100NS + 1, TEST_STAT_LOCAL},
        // NOTE: And the changed one.
        {4, TEST_LOCAL_TIME_100NS + 1, "{\"Size\": 4, \"Metadata\": {\"btime\": \"2025-12-06T05:46:41Z\", \"mtime\": \"2023-11-14T22:13:20.1234568Z\"}}"},
    };
    RemoteVersion noVersion = {0};
    for (u32 i = 0; i < ArrayCount(cases); i += 1)
    {
        testBeginCheckedUpload(noVersion, cases[i].statItem);
        testUpdateTransfers(1.0);
        // NOTE: While S3 is asked: the last moment before the copy.
        if (cases[i].modifiedTime100ns)
        {
            testWriteLocalFile(&g_TestTransfers.scratch, Str8Lit(TEST_UPLOAD_FILE), cases[i].size, cases[i].modifiedTime100ns);
        }
        else
        {
            DeleteFileA(TEST_UPLOAD_FILE);
        }
        Expect(!testUpdateTransfers(1.25).isActive);
        ExpectEq(g_RcloneStub.copyJobCount, 0);
        testExpectFinishedCounts(0, 1);
        Expect(testStr8Is(tdbGetError(&g_TestTransfers.latest[0]), Str8Lit("The local file was changed")));
        testEndTransfers();
    }
}

Test(TransferManagerRefusesBadNames)
{
    typedef struct Case
    {
        Str32 remotePath;
        Str32 localPath;
        b32 isAllowed;
    } Case;
    const Case cases[] =
    {
        {Str32Lit("bucket/a:b.txt"), Str32Lit("C:\\dl\\a:b.txt"), 0},
        {Str32Lit("bucket/a?.txt"), Str32Lit("C:\\dl\\a?.txt"), 0},
        {Str32Lit("bucket/d:r/a.txt"), Str32Lit("C:\\dl\\d:r\\a.txt"), 0},
        {Str32Lit("bucket/a\n.txt"), Str32Lit("C:\\dl\\a\n.txt"), 0},
        {Str32Lit("bucket/a."), Str32Lit("C:\\dl\\a."), 0},
        {Str32Lit("bucket/dir /a.txt"), Str32Lit("C:\\dl\\dir \\a.txt"), 0},
        {Str32Lit("bucket/../a.txt"), Str32Lit("C:\\dl\\..\\a.txt"), 0},
        {Str32Lit("bucket/a\\b.txt"), Str32Lit("C:\\dl\\a\\b.txt"), 0},
        {Str32Lit("bucket/a//b.txt"), Str32Lit("C:\\dl\\a\\\\b.txt"), 0},
        {Str32Lit("bucket/..a .b"), Str32Lit("C:\\dl\\..a .b"), 1},
        // NOTE: Saved under another name, and on a network share.
        {Str32Lit("bucket/a:b.txt"), Str32Lit("\\\\pc\\dl\\ab.txt"), 1},
    };
    for (u32 i = 0; i < ArrayCount(cases); i += 1)
    {
        testBeginTransfers();
        Expect(testOpenTransferFiles());
        Expect(tdbAppendPending(&g_TestTransfers.db, &g_TestTransfers.scratch, TransferDirection_Download,
            RemoteExisting_Overwrite, g_TestNoVersion,
            Str32Lit("Home"), cases[i].remotePath, cases[i].localPath, 1, 0));
        testUpdateTransfers(1.0);
        ExpectEq(g_RcloneStub.copyJobCount, cases[i].isAllowed ? 1 : 0);
        Expect(!testUpdateTransfers(1.25).isActive);
        testExpectFinishedCounts(cases[i].isAllowed, !cases[i].isAllowed);
        if (!cases[i].isAllowed)
        {
            Expect(testStr8Is(tdbGetError(&g_TestTransfers.latest[0]), Str8Lit("Windows doesn't allow this file name")));
        }
        testEndTransfers();
    }
}

Test(TransferManagerCheckFails)
{
    RemoteVersion noVersion = {0};
    testBeginCheckedUpload(noVersion, "null");
    g_RcloneStub.error = "no route to host";
    testUpdateTransfers(1.0);
    Expect(!testUpdateTransfers(1.25).isActive);
    ExpectEq(g_RcloneStub.copyJobCount, 0);
    testExpectFinishedCounts(0, 1);
    Expect(testStr8Is(tdbGetError(&g_TestTransfers.latest[0]), Str8Lit("no route to host")));
    testEndTransfers();
}

Test(TransferManagerCancelsCheck)
{
    RemoteVersion noVersion = {0};
    testBeginCheckedUpload(noVersion, "null");
    g_RcloneStub.unfinishedPollCount = 5;
    testUpdateTransfers(1.0);
    Expect(g_TestTransfers.manager.isChecking);
    xferCancel(&g_TestTransfers.manager, &g_TestTransfers.db, &g_TestTransfers.scratch, 0);
    ExpectEq(g_RcloneStub.stoppedJobId, 1);
    Expect(!testUpdateTransfers(1.25).isActive);
    ExpectEq(g_RcloneStub.copyJobCount, 0);
    testExpectFinishedCounts(0, 0);
    testExpectPendingAfterRestart(0);
    testEndTransfers();

    // NOTE: The check was done before it could stop: still nothing is sent.
    testBeginCheckedUpload(noVersion, "null");
    testUpdateTransfers(1.0);
    g_TestTransfers.manager.isCanceling = 1;
    tdbCancelPending(&g_TestTransfers.db, xferGetSlot(&g_TestTransfers.manager, 0));
    Expect(!testUpdateTransfers(1.25).isActive);
    ExpectEq(g_RcloneStub.copyJobCount, 0);
    testExpectFinishedCounts(0, 0);
    testEndTransfers();
}

Test(TransferManagerPauses)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    g_RcloneStub.copyUnfinishedPollCount = 5;
    Expect(testAppendNumbered(1));
    testUpdateTransfers(1.0);

    // NOTE: Active until rclone stopped the copy. Pausing twice stops it once.
    xferPause(manager, scratch);
    ExpectEq(g_RcloneStub.stoppedJobId, g_RcloneStub.copyJobIds[0]);
    g_RcloneStub.stoppedJobId = 0;
    xferPause(manager, scratch);
    ExpectEq(g_RcloneStub.stoppedJobId, 0);
    Expect(testUpdateTransfers(1.25).isActive);
    Expect(!testUpdateTransfers(1.5).isActive);
    Expect(!manager->jobId && !manager->isStoppingForPause);

    // NOTE: A new one waits behind the stopped one.
    Expect(testAppendNumbered(2));
    Expect(!testUpdateTransfers(1.75).isActive);
    ExpectEq(manager->usedSlotCount, 2);
    ExpectEq(xferGetSlot(manager, 0)->size, 1);
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    testExpectFinishedCounts(0, 0);

    xferResume(manager);
    Expect(testUpdateTransfers(2.0).isActive);
    ExpectEq(g_RcloneStub.copyJobCount, 2);
    ExpectEq(xferGetSlot(manager, 0)->size, 1);

    // NOTE: Resumed before the copy stopped: it starts again, and nothing failed.
    xferPause(manager, scratch);
    xferResume(manager);
    testUpdateTransfers(2.25);
    ExpectEq(g_RcloneStub.copyJobCount, 2);
    g_RcloneStub.copyUnfinishedPollCount = 0;
    testUpdateTransfers(2.5);
    ExpectEq(g_RcloneStub.copyJobCount, 3);
    ExpectEq(manager->usedSlotCount, 2);
    testUpdateTransfers(2.75);
    Expect(!testUpdateTransfers(3.0).isActive);
    testExpectFinishedCounts(2, 0);
    testExpectPendingAfterRestart(0);
    testEndTransfers();
}

Test(TransferManagerPausesTooLate)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    Expect(testOpenTransferFiles());
    g_RcloneStub.copyUnfinishedPollCount = 5;
    g_RcloneStub.isStopTooLate = 1;
    Expect(testAppendNumbered(1));
    Expect(testAppendNumbered(2));
    testUpdateTransfers(1.0);
    xferPause(manager, &g_TestTransfers.scratch);
    testUpdateTransfers(1.25);
    Expect(!testUpdateTransfers(1.5).isActive);
    ExpectEq(manager->usedSlotCount, 1);
    ExpectEq(xferGetSlot(manager, 0)->size, 2);
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    testExpectFinishedCounts(1, 0);

    // NOTE: The pause isn't saved, the waiting one is.
    testExpectPendingAfterRestart(1);
    ExpectEq(g_TestTransfers.record.size, 2);
    testEndTransfers();
}

Test(TransferManagerCancelsPaused)
{
    testBeginTransfers();
    TransferManager* manager = &g_TestTransfers.manager;
    TransferDb* db = &g_TestTransfers.db;
    MemoryStack* scratch = &g_TestTransfers.scratch;
    Expect(testOpenTransferFiles());
    g_RcloneStub.copyUnfinishedPollCount = 5;
    for (u32 i = 1; i <= 3; i += 1)
    {
        Expect(testAppendNumbered(i));
    }
    testUpdateTransfers(1.0);

    // NOTE: Canceled while it stops: it doesn't stay.
    xferPause(manager, scratch);
    xferCancel(manager, db, scratch, 0);
    testUpdateTransfers(1.25);
    testUpdateTransfers(1.5);
    ExpectEq(manager->usedSlotCount, 2);
    ExpectEq(xferGetSlot(manager, 0)->size, 2);

    // NOTE: The first one has no job now: it leaves at once.
    xferCancel(manager, db, scratch, 0);
    ExpectEq(manager->usedSlotCount, 1);
    ExpectEq(xferGetSlot(manager, 0)->size, 3);
    xferCancelAll(manager, db, scratch);
    ExpectEq(manager->usedSlotCount, 0);
    Expect(!testUpdateTransfers(1.75).isActive);
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    testExpectFinishedCounts(0, 0);
    testExpectPendingAfterRestart(0);
    testEndTransfers();
}

Test(TransferManagerPausesCheck)
{
    RemoteVersion noVersion = {0};
    testBeginCheckedUpload(noVersion, "null");
    TransferManager* manager = &g_TestTransfers.manager;
    g_RcloneStub.unfinishedPollCount = 5;
    testUpdateTransfers(1.0);
    Expect(manager->isChecking);
    xferPause(manager, &g_TestTransfers.scratch);
    ExpectEq(g_RcloneStub.stoppedJobId, 1);
    Expect(!testUpdateTransfers(1.25).isActive);
    ExpectEq(manager->usedSlotCount, 1);

    // NOTE: The next check is done before it could stop: still nothing is sent before Resume.
    g_RcloneStub.unfinishedPollCount = 0;
    xferResume(manager);
    testUpdateTransfers(1.5);
    Expect(manager->isChecking);
    manager->isPaused = 1;
    manager->isStoppingForPause = 1;
    Expect(!testUpdateTransfers(1.75).isActive);
    ExpectEq(manager->usedSlotCount, 1);
    ExpectEq(g_RcloneStub.copyJobCount, 0);
    testExpectFinishedCounts(0, 0);

    xferResume(manager);
    testUpdateTransfers(2.0);
    testUpdateTransfers(2.25);
    ExpectEq(g_RcloneStub.copyJobCount, 1);
    Expect(!testUpdateTransfers(2.5).isActive);
    testExpectFinishedCounts(1, 0);
    testEndTransfers();
}

#undef MM_SCOPE_NAME
