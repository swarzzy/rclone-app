// Folder transfer tests (FolderTransfer.c), on the rclone stub and the transfer files of TransferTests.c.

#define TEST_TREE_DIR(path, name) \
    "{\"Path\": \"" path "\", \"Name\": \"" name "\", \"Size\": -1, \"ModTime\": \"\", \"IsDir\": true}"
#define TEST_TREE_FILE(path, name, size) \
    "{\"Path\": \"" path "\", \"Name\": \"" name "\", \"Size\": " #size ", \"ModTime\": \"\", \"IsDir\": false}"

static FolderTransferResult testUpdateFolder(FolderTransfer* folder, f64 nowSeconds)
{
    TransferRemote remote =
    {
        .name = Str32Lit("Home"),
        .connection =
        {
            .endpoint = Str32Lit("home-host"),
        },
    };
    Scratch scratch =
    {
        .first = &g_TestTransfers.scratch,
        .second = &g_TestTransfers.secondScratch,
    };
    return folderUpdate(folder, &g_TestTransfers.db, scratch, &remote, 1, nowSeconds);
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
        .existing = RemoteExisting_Fail,
        .remoteName = Str32Lit("Home"),
        .remotePath = Str32Lit("bucket/up/photos"),
        .localPath = Str32Lit("C:\\my\\photos"),
    };
    return folder;
}

static b32 testNextQueuedIs(TransferDirection direction, RemoteExisting existing, Str8 remotePath, Str8 localPath, uptr size)
{
    return testReadNext() && g_TestTransfers.record.existing == existing &&
        testRecordIs(&g_TestTransfers.record, direction, remotePath, localPath, size);
}

static const RemoteTreeFile* testFindFolderFile(const FolderTransferResult* result, Str32 path)
{
    for (u32 i = 0; i < result->fileCount; i += 1)
    {
        if (str32Equals(result->files[i].path, path))
        {
            return &result->files[i];
        }
    }
    return 0;
}

static FolderTransferResult testFinishFolder(FolderTransfer* folder)
{
    FolderTransferResult result = {0};
    for (u32 i = 1; i < 20 && !result.isFinished; i += 1)
    {
        testRewindFolderResult();
        result = testUpdateFolder(folder, i);
    }
    Expect(result.isFinished);
    return result;
}

Test(FolderUpload)
{
    testBeginTransfers();
    Expect(testOpenTransferFiles());
    FolderTransfer folder = testMakeFolder(TransferDirection_Upload);
    g_RcloneStub.unfinishedPollCount = 1;
    // NOTE: In no order. "b" is a folder in S3 and a file here. "emptied" has a file only in S3.
    g_RcloneStub.remoteTree = TEST_TREE_FILE("bucket/up/photos/sub/same.txt", "same.txt", 1) ", "
        TEST_TREE_DIR("bucket/up/photos/b", "b") ", "
        TEST_TREE_FILE("bucket/up/photos/sub/changed.txt", "changed.txt", 7) ", "
        TEST_TREE_FILE("bucket/up/photos/sub/.dir", ".dir", 0) ", "
        TEST_TREE_FILE("bucket/up/photos/b/there.txt", "there.txt", 1) ", "
        TEST_TREE_FILE("bucket/up/photos/emptied/sub/old.txt", "old.txt", 1) ", "
        TEST_TREE_FILE("bucket/up/photos/sub.txt", "sub.txt", 9);
    g_RcloneStub.tree = TEST_TREE_FILE("photos/a.txt", "a.txt", 3) ", " TEST_TREE_DIR("photos/sub", "sub") ", "
        TEST_TREE_DIR("photos/empty", "empty") ", " TEST_TREE_FILE("photos/empty/.dir", ".dir", 0) ", "
        TEST_TREE_DIR("photos/outer", "outer") ", " TEST_TREE_DIR("photos/outer/inner", "inner") ", "
        TEST_TREE_FILE("photos/outer.txt", "outer.txt", 1) ", " TEST_TREE_DIR("photos/emptied", "emptied") ", "
        TEST_TREE_FILE("photos/b", "b", 4) ", " TEST_TREE_FILE("photos/sub.txt", "sub.txt", 9) ", "
        "{\"Path\": \"photos/sub/changed.txt\", \"Name\": \"changed.txt\", \"Size\": 5000000000, \"ModTime\": \"2023-11-14T14:13:20.1234567-08:00\", \"IsDir\": false}";
    Expect(!testUpdateFolder(&folder, 1.0).isFinished);
    Expect(strstr(g_RcloneStub.lastRemoteTreeInput, "home-host"));
    Expect(strstr(g_RcloneStub.lastRemoteTreeInput, "\"remote\": \"bucket/up/photos\", \"opt\": {\"recurse\": true"));

    // NOTE: No poll before XFER_POLL_INTERVAL_SECONDS passed.
    testUpdateFolder(&folder, 1.03125);
    ExpectEq(g_RcloneStub.pollsLeft, 1);

    FolderTransferResult result = testFinishFolder(&folder);
    Expect(strstr(g_RcloneStub.lastListInput, "{\"fs\": \":local,encoding=Raw:C:\\\\my\\\\\", \"remote\": \"photos\", \"opt\": {\"recurse\": true"));
    Expect(!result.error.size && !result.failedCount);
    Expect(!result.needsDirMarker);
    // NOTE: The 5 files and the folders "empty" and "outer/inner".
    ExpectEq(result.fileCount, 7);
    const RemoteTreeFile* addedFile = testFindFolderFile(&result, Str32Lit("a.txt"));
    const RemoteTreeFile* changedFile = testFindFolderFile(&result, Str32Lit("sub/changed.txt"));
    const RemoteTreeFile* formerFolder = testFindFolderFile(&result, Str32Lit("b"));
    const RemoteTreeFile* nestedFile = testFindFolderFile(&result, Str32Lit("sub.txt"));
    const RemoteTreeFile* emptyFolder = testFindFolderFile(&result, Str32Lit("empty"));
    Expect(addedFile && !addedFile->isInS3 && addedFile->size == 3);
    Expect(changedFile && changedFile->isInS3 && changedFile->size == 5000000000 && changedFile->modifiedTime100ns == 17000000001234567);
    Expect(formerFolder && !formerFolder->isInS3);
    Expect(nestedFile && nestedFile->isInS3);
    Expect(emptyFolder && emptyFolder->isDir);
    Expect(testFindFolderFile(&result, Str32Lit("outer/inner")));
    ExpectEq(g_TestTransfers.db.pending.size, 0);
    ExpectEq(g_RcloneStub.mkdirInputs[0], 0);

    // NOTE: A folder that isn't in S3 yet.
    g_RcloneStub.remoteTree = "";
    g_RcloneStub.tree = TEST_TREE_FILE("photos/a.txt", "a.txt", 3);
    result = testFinishFolder(&folder);
    Expect(!result.error.size && result.fileCount == 1 && !result.files[0].isInS3 && !result.needsDirMarker);

    // NOTE: The empty folder has its ".dir" already.
    g_RcloneStub.remoteTree = TEST_TREE_FILE("bucket/up/photos/.dir", ".dir", 0) ", "
        TEST_TREE_FILE("bucket/up/photos/sub/.dir", ".dir", 0);
    g_RcloneStub.tree = TEST_TREE_DIR("photos/sub", "sub");
    result = testFinishFolder(&folder);
    Expect(!result.error.size && !result.fileCount && !result.needsDirMarker);

    // NOTE: The picked folder is empty itself: new, with only its own ".dir" here, and with a file in S3.
    g_RcloneStub.remoteTree = "";
    g_RcloneStub.tree = "";
    result = testFinishFolder(&folder);
    Expect(!result.error.size && !result.fileCount && result.needsDirMarker);

    g_RcloneStub.tree = TEST_TREE_FILE("photos/.dir", ".dir", 0);
    result = testFinishFolder(&folder);
    Expect(!result.error.size && !result.fileCount && result.needsDirMarker);

    g_RcloneStub.remoteTree = TEST_TREE_FILE("bucket/up/photos/old.txt", "old.txt", 1);
    result = testFinishFolder(&folder);
    Expect(!result.error.size && !result.fileCount && !result.needsDirMarker);
    testRewindFolderResult();
    testEndTransfers();
}

Test(FolderDownload)
{
    testBeginTransfers();
    Expect(testOpenTransferFiles());
    FolderTransfer folder = testMakeFolder(TransferDirection_Download);
    folder.existing = RemoteExisting_Skip;
    g_RcloneStub.tree = TEST_TREE_DIR("bucket/up/photos/empty", "empty") ", " TEST_TREE_DIR("bucket/up/photos/dir", "dir") ", "
        TEST_TREE_FILE("bucket/up/photos/.dir", ".dir", 0) ", " TEST_TREE_FILE("bucket/up/photos/empty/.dir", ".dir", 0) ", "
        TEST_TREE_FILE("bucket/up/photos/dir/a?.txt", "a?.txt", 3);
    Expect(!testUpdateFolder(&folder, 1.0).isFinished);
    Expect(strstr(g_RcloneStub.lastListInput, "home-host"));
    Expect(strstr(g_RcloneStub.lastListInput, "\"remote\": \"bucket/up/photos\", \"opt\": {\"recurse\": true"));
    FolderTransferResult result = testUpdateFolder(&folder, 1.25);
    Expect(result.isFinished && !result.error.size);

    // NOTE: Also a name Windows doesn't allow: it fails when its turn comes.
    Expect(testNextQueuedIs(TransferDirection_Download, RemoteExisting_Skip,
        Str8Lit("bucket/up/photos/dir/a?.txt"), Str8Lit("C:\\my\\photos\\dir\\a?.txt"), 3));
    Expect(!testReadNext());
    Expect(!strcmp(g_RcloneStub.mkdirInputs,
        "{\"fs\": \":local,encoding=Raw:C:\\\\my\\\\photos\", \"remote\": \"\"}\n"
        "{\"fs\": \":local,encoding=Raw:C:\\\\my\\\\photos\", \"remote\": \"empty\"}\n"
        "{\"fs\": \":local,encoding=Raw:C:\\\\my\\\\photos\", \"remote\": \"dir\"}\n"));
    testRewindFolderResult();
    testEndTransfers();
}

Test(FolderDownloadBadFolderNames)
{
    testBeginTransfers();
    Expect(testOpenTransferFiles());
    FolderTransfer folder = testMakeFolder(TransferDirection_Download);
    g_RcloneStub.tree = TEST_TREE_DIR("bucket/up/photos/..", "..") ", " TEST_TREE_DIR("bucket/up/photos/d:r", "d:r") ", "
        TEST_TREE_DIR("bucket/up/photos/..\\\\x", "x") ", " TEST_TREE_FILE("bucket/up/photos/../x.txt", "x.txt", 1);
    testUpdateFolder(&folder, 1.0);
    FolderTransferResult result = testUpdateFolder(&folder, 1.25);
    Expect(result.isFinished && !result.error.size);
    ExpectEq(result.failedCount, 0);
    Expect(testReadNext());
    Expect(!testReadNext());
    Expect(!strcmp(g_RcloneStub.mkdirInputs, "{\"fs\": \":local,encoding=Raw:C:\\\\my\\\\photos\", \"remote\": \"\"}\n"));
    testRewindFolderResult();
    testEndTransfers();
}

Test(FolderQueuesNothing)
{
    testBeginTransfers();
    Expect(testOpenTransferFiles());
    g_RcloneStub.tree = TEST_TREE_FILE("photos/a.txt", "a.txt", 3);

    // NOTE: A side that couldn't be listed.
    FolderTransfer folder = testMakeFolder(TransferDirection_Upload);
    g_RcloneStub.error = "directory not found";
    FolderTransferResult result = testFinishFolder(&folder);
    Expect(str32Equals(result.error, Str32Lit("directory not found")));
    ExpectEq(result.fileCount, 0);
    testRewindFolderResult();

    // NOTE: A failed listing, with rclone's error.
    FolderTransfer failedFolder = testMakeFolder(TransferDirection_Download);
    g_RcloneStub.error = "no such bucket";
    result = testFinishFolder(&failedFolder);
    Expect(str32Equals(result.error, Str32Lit("no such bucket")));
    testRewindFolderResult();

    // NOTE: A key with an empty folder name.
    g_RcloneStub.error = 0;
    g_RcloneStub.tree = TEST_TREE_FILE("bucket/up/photos//a.txt", "a.txt", 3);
    FolderTransfer folderWithEmptyNameInside = testMakeFolder(TransferDirection_Download);
    result = testFinishFolder(&folderWithEmptyNameInside);
    Expect(result.error.size && str32StartsWith(result.error, Str32Lit("S3 has a key with an empty folder name")));
    testRewindFolderResult();
    g_RcloneStub.tree = TEST_TREE_FILE("photos/a.txt", "a.txt", 3);

    // NOTE: A canceled one.
    testUpdateFolder(&folder, 2.0);
    i64 jobId = folder.job.id;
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
