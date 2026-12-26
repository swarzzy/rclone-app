// Folder transfer tests (FolderTransfer.c), on the rclone stub and the transfer files of TransferTests.c.

#define TEST_TREE_DIR(path, name) "{\"Path\": \"" path "\", \"Name\": \"" name "\", \"Size\": -1, \"ModTime\": \"\", \"IsDir\": true}"
#define TEST_TREE_FILE(path, name, size) "{\"Path\": \"" path "\", \"Name\": \"" name "\", \"Size\": " #size ", \"ModTime\": \"\", \"IsDir\": false}"

static FolderTransferResult testUpdateFolder(FolderTransfer* folder, f64 now)
{
    TransferRemote remote =
    {
        .name = Str32Lit("Home"),
        .connection = {.endpoint = Str32Lit("home-host")},
    };
    Scratch scratch =
    {
        .first = &g_TestTransfers.scratch,
        .second = &g_TestTransfers.secondScratch,
    };
    return folderUpdate(folder, &g_TestTransfers.db, scratch, &remote, 1, now);
}

// NOTE: The listing and its error stay on it, as on the app's frame stack.
static void testRewindFolderResult(void)
{
    MemoryStackMark empty = {0};
    mmStackRewind(&g_TestTransfers.secondScratch, empty);
}

static FolderTransfer testMakeFolder(TransferDirection direction)
{
    FolderTransfer folder =
    {
        .direction = direction,
        .existing = RcloneExisting_Fail,
        .remoteName = Str32Lit("Home"),
        .remotePath = Str32Lit("bucket/up/photos"),
        .localPath = Str32Lit("C:\\my\\photos"),
        .dirMarkerPath = Str32Lit("C:\\app\\dir-marker"),
    };
    return folder;
}

static b32 testNextQueuedIs(TransferDirection direction, RcloneExisting existing, Str8 remotePath, Str8 localPath, uptr size)
{
    return testReadNext() && g_TestTransfers.record.existing == existing &&
        testRecordIs(&g_TestTransfers.record, direction, remotePath, localPath, size);
}

Test(FolderUpload)
{
    testBeginTransfers();
    Expect(testOpenTransferFiles());
    FolderTransfer folder = testMakeFolder(TransferDirection_Upload);
    g_RcloneStub.unfinishedPollCount = 1;
    g_RcloneStub.tree = TEST_TREE_FILE("photos/a.txt", "a.txt", 3) ", " TEST_TREE_DIR("photos/sub", "sub") ", "
        TEST_TREE_DIR("photos/empty", "empty") ", " TEST_TREE_FILE("photos/.dir", ".dir", 0) ", "
        TEST_TREE_FILE("photos/sub/b.txt", "b.txt", 5000000000);
    Expect(!testUpdateFolder(&folder, 1.0).isFinished);
    Expect(strstr(g_RcloneStub.lastListInput, "{\"fs\": \"C:\\\\my\\\\\", \"remote\": \"photos\", \"opt\": {\"recurse\": true"));

    // NOTE: No poll before XFER_POLL_INTERVAL passed, and nothing is queued while rclone still lists.
    testUpdateFolder(&folder, 1.03125);
    ExpectEq(g_RcloneStub.pollsLeft, 1);
    Expect(!testUpdateFolder(&folder, 1.25).isFinished);
    ExpectEq(g_TestTransfers.db.pending.size, 0);

    FolderTransferResult result = testUpdateFolder(&folder, 1.5);
    Expect(result.isFinished && !result.error.size);
    ExpectEq(result.queuedCount, 5);
    Expect(!result.badNameCount && !result.failedCount);
    Str8 marker = Str8Lit("C:\\app\\dir-marker");
    Expect(testNextQueuedIs(TransferDirection_Upload, RcloneExisting_Skip, Str8Lit("bucket/up/photos/.dir"), marker, 0));
    Expect(testNextQueuedIs(TransferDirection_Upload, RcloneExisting_Skip, Str8Lit("bucket/up/photos/sub/.dir"), marker, 0));
    Expect(testNextQueuedIs(TransferDirection_Upload, RcloneExisting_Skip, Str8Lit("bucket/up/photos/empty/.dir"), marker, 0));
    Expect(testNextQueuedIs(TransferDirection_Upload, RcloneExisting_Fail, Str8Lit("bucket/up/photos/a.txt"), Str8Lit("C:\\my\\photos\\a.txt"), 3));
    Expect(testNextQueuedIs(TransferDirection_Upload, RcloneExisting_Fail, Str8Lit("bucket/up/photos/sub/b.txt"), Str8Lit("C:\\my\\photos\\sub\\b.txt"), 5000000000));
    Expect(!testReadNext());
    ExpectEq(g_RcloneStub.mkdirInputs[0], 0);
    testRewindFolderResult();
    testEndTransfers();
}

Test(FolderDownload)
{
    testBeginTransfers();
    Expect(testOpenTransferFiles());
    FolderTransfer folder = testMakeFolder(TransferDirection_Download);
    folder.existing = RcloneExisting_Skip;
    g_RcloneStub.tree = TEST_TREE_DIR("bucket/up/photos/empty", "empty") ", " TEST_TREE_DIR("bucket/up/photos/d:r", "d:r") ", "
        TEST_TREE_FILE("bucket/up/photos/.dir", ".dir", 0) ", " TEST_TREE_FILE("bucket/up/photos/empty/.dir", ".dir", 0) ", "
        TEST_TREE_FILE("bucket/up/photos/d:r/a?.txt", "a?.txt", 3);
    Expect(!testUpdateFolder(&folder, 1.0).isFinished);
    Expect(strstr(g_RcloneStub.lastListInput, "home-host"));
    Expect(strstr(g_RcloneStub.lastListInput, "\"remote\": \"bucket/up/photos\", \"opt\": {\"recurse\": true"));
    FolderTransferResult result = testUpdateFolder(&folder, 1.25);
    Expect(result.isFinished && !result.error.size);
    ExpectEq(result.queuedCount, 1);

    // NOTE: Names keep the characters Windows doesn't allow: rclone replaces them.
    Expect(testNextQueuedIs(TransferDirection_Download, RcloneExisting_Skip, Str8Lit("bucket/up/photos/d:r/a?.txt"), Str8Lit("C:\\my\\photos\\d:r\\a?.txt"), 3));
    Expect(!testReadNext());
    Expect(!strcmp(g_RcloneStub.mkdirInputs,
        "{\"fs\": \"C:\\\\my\\\\photos\", \"remote\": \"\"}\n"
        "{\"fs\": \"C:\\\\my\\\\photos\", \"remote\": \"empty\"}\n"
        "{\"fs\": \"C:\\\\my\\\\photos\", \"remote\": \"d:r\"}\n"));
    testRewindFolderResult();
    testEndTransfers();
}

Test(FolderLeavesOutBadNames)
{
    testBeginTransfers();
    Expect(testOpenTransferFiles());
    FolderTransfer folder = testMakeFolder(TransferDirection_Download);
    g_RcloneStub.tree = TEST_TREE_FILE("bucket/up/photos/..\\\\..\\\\x.txt", "x", 1) ", " TEST_TREE_FILE("bucket/up/photos/../x.txt", "x.txt", 1) ", "
        TEST_TREE_FILE("bucket/up/photos/a/./x.txt", "x.txt", 1) ", " TEST_TREE_FILE("bucket/up/photos/a//x.txt", "x.txt", 1) ", "
        TEST_TREE_DIR("bucket/up/photos/..", "..") ", " TEST_TREE_FILE("bucket/up/photos/..x..", "..x..", 7);
    testUpdateFolder(&folder, 1.0);
    FolderTransferResult result = testUpdateFolder(&folder, 1.25);
    Expect(result.isFinished);
    ExpectEq(result.badNameCount, 5);
    ExpectEq(result.queuedCount, 1);
    Expect(testReadNext());
    ExpectEq(g_TestTransfers.record.size, 7);
    Expect(!strcmp(g_RcloneStub.mkdirInputs, "{\"fs\": \"C:\\\\my\\\\photos\", \"remote\": \"\"}\n"));
    testRewindFolderResult();
    testEndTransfers();
}

Test(FolderQueuesNothing)
{
    testBeginTransfers();
    Expect(testOpenTransferFiles());
    g_RcloneStub.tree = TEST_TREE_FILE("photos/a.txt", "a.txt", 3);

    // NOTE: A failed listing, with rclone's error.
    FolderTransfer folder = testMakeFolder(TransferDirection_Upload);
    g_RcloneStub.error = "directory not found";
    testUpdateFolder(&folder, 1.0);
    FolderTransferResult result = testUpdateFolder(&folder, 1.25);
    Expect(result.isFinished && str32Equals(result.error, Str32Lit("directory not found")));
    testRewindFolderResult();

    // NOTE: A canceled one.
    g_RcloneStub.error = 0;
    testUpdateFolder(&folder, 2.0);
    i64 jobId = folder.jobId;
    Expect(jobId != 0);
    folderCancel(&folder, &g_TestTransfers.scratch);
    ExpectEq(g_RcloneStub.stoppedJobId, jobId);

    // NOTE: A remote that is gone, a folder name that would leave the chosen folder, and a target folder that can't be made.
    FolderTransfer download = testMakeFolder(TransferDirection_Download);
    download.remoteName = Str32Lit("Gone");
    result = testUpdateFolder(&download, 3.0);
    Expect(result.isFinished && result.error.size);
    download.remoteName = Str32Lit("Home");
    download.remotePath = Str32Lit("bucket/up/..\\..\\photos");
    result = testUpdateFolder(&download, 3.25);
    Expect(result.isFinished && result.error.size);
    download.remotePath = Str32Lit("bucket/up/photos");
    g_RcloneStub.tree = TEST_TREE_FILE("bucket/up/photos/a.txt", "a.txt", 3);
    g_RcloneStub.mkdirError = "a file is there";
    testUpdateFolder(&download, 4.0);
    result = testUpdateFolder(&download, 4.25);
    Expect(result.isFinished && !result.error.size);
    ExpectEq(result.failedCount, 1);
    ExpectEq(g_TestTransfers.db.pending.size, 0);
    testRewindFolderResult();
    testEndTransfers();
}
