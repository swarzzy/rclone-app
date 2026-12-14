// Remote file source tests (RemoteFileSource.c, mocked).

// NOTE: A private root and config beside the test exe. Keep the working directory elsewhere.
typedef struct TestRemote
{
    RemoteFileSource source;
    char configFileName[64];
    wchar_t configPath[MAX_PATH];
    wchar_t rootPath[MAX_PATH];
} TestRemote;

static b32 testCreateRemote(TestRemote* remote)
{
    wchar_t exePath[MAX_PATH];
    DWORD length = GetModuleFileNameW(0, exePath, ArrayCount(exePath));
    if (!length || length == ArrayCount(exePath) || !remoteCreate(&remote->source))
    {
        return 0;
    }
    wcsrchr(exePath, L'\\')[1] = 0;
    DWORD processId = GetCurrentProcessId();
    snprintf(remote->configFileName, sizeof(remote->configFileName), "remote-%lu.conf", processId);
    remote->source.configFileName = remote->configFileName;
    swprintf(remote->configPath, MAX_PATH, L"%ls%hs", exePath, remote->configFileName);
    swprintf(remote->rootPath, MAX_PATH, L"%lstest café %lu", exePath, processId);
    FILE* config = _wfopen(remote->configPath, L"wb");
    if (!config)
    {
        return 0;
    }
    fprintf(config, "test café %lu\r\n0.75\r\n", processId);
    fclose(config);
    return CreateDirectoryW(remote->rootPath, 0);
}

static void testRemoveRemote(TestRemote* remote)
{
    Expect(RemoveDirectoryW(remote->rootPath));
    Expect(DeleteFileW(remote->configPath));
    sysFreePages(remote->source.stack.memory);
}

Test(RemoteFileSourceDisk)
{
    TestRemote remote = {0};
    Require(testCreateRemote(&remote));
    wchar_t rootFilePath[MAX_PATH];
    wchar_t dirPath[MAX_PATH];
    wchar_t childPath[MAX_PATH];
    wchar_t filePath[MAX_PATH];
    swprintf(rootFilePath, MAX_PATH, L"%ls\\empty.txt", remote.rootPath);
    swprintf(dirPath, MAX_PATH, L"%ls\\café", remote.rootPath);
    swprintf(childPath, MAX_PATH, L"%ls\\empty", dirPath);
    swprintf(filePath, MAX_PATH, L"%ls\\文😀.txt", dirPath);
    FILE* rootFile = _wfopen(rootFilePath, L"wb");
    Require(rootFile);
    fclose(rootFile);
    Require(CreateDirectoryW(dirPath, 0));
    Require(CreateDirectoryW(childPath, 0));
    HANDLE file = CreateFileW(filePath, GENERIC_WRITE, 0, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, 0);
    Require(file != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    Expect(WriteFile(file, "hello", 5, &written, 0));
    SYSTEMTIME time =
    {
        .wYear = 2024,
        .wMonth = 1,
        .wDay = 1,
        .wMilliseconds = 777,
    };
    FILETIME modifiedTime;
    Expect(SystemTimeToFileTime(&time, &modifiedTime));
    Expect(SetFileTime(file, 0, 0, &modifiedTime));
    CloseHandle(file);

    RemoteFileSource* source = &remote.source;
    remoteStartListDir(source, Str32Lit(""), 1.0);
    Expect(!remotePollListDir(source, 1.74).isFinished);
    RemoteListDirResult result = remotePollListDir(source, 1.75);
    Expect(result.isFinished && !result.hasFailed);
    if (ExpectEq(result.listing.fileCount, 1))
    {
        Expect(str32Equals(result.listing.files[0].key, Str32Lit("empty.txt")));
        ExpectEq(result.listing.files[0].size, 0);
    }
    if (ExpectEq(result.listing.childDirCount, 1))
    {
        Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("café")));
        remoteStartListDir(source, result.listing.childDirNames[0], 2.0);
        result = remotePollListDir(source, 3.0);
        Expect(result.isFinished && !result.hasFailed);
        if (ExpectEq(result.listing.fileCount, 1))
        {
            RemoteFile* entry = result.listing.files;
            Expect(str32Equals(entry->key, Str32Lit("café/文😀.txt")));
            ExpectEq(entry->size, 5);
            ExpectEq(entry->modifiedTime, 1704067200);
        }
        if (ExpectEq(result.listing.childDirCount, 1))
        {
            Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("café/empty")));
        }
    }
    remoteStartListDir(source, Str32Lit("café/empty"), 4.0);
    result = remotePollListDir(source, 5.0);
    Expect(result.isFinished && !result.hasFailed);
    ExpectEq(result.listing.childDirCount, 0);
    ExpectEq(result.listing.fileCount, 0);
    remoteStartListDir(source, Str32Lit("empty.txt"), 5.0);
    Expect(remotePollListDir(source, 6.0).hasFailed);
    Expect(DeleteFileW(rootFilePath));
    Expect(DeleteFileW(filePath));
    Expect(RemoveDirectoryW(childPath));
    Expect(RemoveDirectoryW(dirPath));
    testRemoveRemote(&remote);
}

Test(RemoteFileSourceVirtualDir)
{
    TestRemote remote = {0};
    Require(testCreateRemote(&remote));
    wchar_t fixturePath[MAX_PATH];
    swprintf(fixturePath, MAX_PATH, L"%ls\\any name.virtual_dir", remote.rootPath);
    FILE* fixture = _wfopen(fixturePath, L"wb");
    Require(fixture);
    fputs("7 a/b/sub/x\n23 count=3 a/b/café{n} {n}.txt\r\n0 a/b/sub/y\n5 a/bb/other\n", fixture);
    fclose(fixture);

    RemoteFileSource* source = &remote.source;
    remoteStartListDir(source, Str32Lit(""), 0.0);
    RemoteListDirResult result = remotePollListDir(source, 1.0);
    Expect(result.isFinished && !result.hasFailed);
    ExpectEq(result.listing.fileCount, 0);
    if (ExpectEq(result.listing.childDirCount, 1))
    {
        Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("a")));
    }
    remoteStartListDir(source, Str32Lit("a/b"), 1.0);
    result = remotePollListDir(source, 2.0);
    Expect(result.isFinished && !result.hasFailed);
    if (ExpectEq(result.listing.childDirCount, 1))
    {
        Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("a/b/sub")));
    }
    if (ExpectEq(result.listing.fileCount, 3))
    {
        Expect(str32Equals(result.listing.files[0].key, Str32Lit("a/b/café1 1.txt")));
        Expect(str32Equals(result.listing.files[2].key, Str32Lit("a/b/café3 3.txt")));
        ExpectEq(result.listing.files[2].size, 23);
        ExpectEq(result.listing.files[0].modifiedTime, 1765000000);
        ExpectEq(result.listing.files[2].modifiedTime, 1765000000);
    }
    Expect(DeleteFileW(fixturePath));
    testRemoveRemote(&remote);
}

Test(RemoteFileSourceFailures)
{
    TestRemote remote = {0};
    Require(testCreateRemote(&remote));
    RemoteFileSource* source = &remote.source;
    remoteStartListDir(source, Str32Lit("missing"), 0.0);
    RemoteListDirResult result = remotePollListDir(source, 1.0);
    Expect(result.isFinished && result.hasFailed);
    remoteStartListDir(source, Str32Lit(".."), 0.0);
    Expect(remotePollListDir(source, 1.0).hasFailed);

    wchar_t fixturePath[MAX_PATH];
    swprintf(fixturePath, MAX_PATH, L"%ls\\broken.virtual_dir", remote.rootPath);
    HANDLE lockedFile = CreateFileW(fixturePath, GENERIC_WRITE, 0, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, 0);
    Require(lockedFile != INVALID_HANDLE_VALUE);
    remoteStartListDir(source, Str32Lit(""), 0.0);
    Expect(remotePollListDir(source, 1.0).hasFailed);
    CloseHandle(lockedFile);
    FILE* fixture = _wfopen(fixturePath, L"wb");
    Require(fixture);
    fputs("4 a/b\n5 count=2 a/b\n", fixture);
    fclose(fixture);
    remoteStartListDir(source, Str32Lit("a"), 0.0);
    result = remotePollListDir(source, 1.0);
    Expect(result.isFinished && result.hasFailed);
    ExpectEq(result.listing.fileCount, 0);
    Expect(DeleteFileW(fixturePath));

    Expect(RemoveDirectoryW(remote.rootPath));
    remoteStartListDir(source, Str32Lit(""), 0.0);
    Expect(remotePollListDir(source, 1.0).hasFailed);
    Expect(DeleteFileW(remote.configPath));
    remoteStartListDir(source, Str32Lit(""), 0.0);
    Expect(remotePollListDir(source, 1.0).hasFailed);
    sysFreePages(source->stack.memory);
}

Test(RemoteFileSourceListsAfterDelay)
{
    RemoteFileSource remote = {0};
    Require(remoteCreate(&remote));
    remote.configFileName = "remote-test.conf";
    remoteStartListDir(&remote, Str32Lit("fake-bucket"), 2.0);
    Expect(!remotePollListDir(&remote, 2.0 + REMOTE_FAKE_DELAY_SECONDS / 2).isFinished);

    RemoteListDirResult result = remotePollListDir(&remote, 2.0 + REMOTE_FAKE_DELAY_SECONDS);
    Expect(result.isFinished);
    Expect(!result.hasFailed);
    Require(result.listing.childDirCount == 3);
    Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("fake-bucket/huge")));
    Require(result.listing.fileCount == 3);
    Expect(str32Equals(result.listing.files[0].key, Str32Lit("fake-bucket/a&b.txt")));
    ExpectEq(result.listing.files[0].size, 5);
    // NOTE: A result comes once.
    Expect(!remotePollListDir(&remote, 20.0).isFinished);

    remoteStartListDir(&remote, Str32Lit("fake-bucket/many"), 30.0);
    result = remotePollListDir(&remote, 31.0);
    Require(result.listing.fileCount == 300);
    Expect(str32Equals(result.listing.files[299].key, Str32Lit("fake-bucket/many/file300.txt")));
    ExpectEq(result.listing.files[299].size, 3 + 299 * 7919 % 100000);
    sysFreePages(remote.stack.memory);
}

Test(RemoteFileSourceNewFetchReplacesOld)
{
    RemoteFileSource remote = {0};
    Require(remoteCreate(&remote));
    remote.configFileName = "remote-test.conf";
    remoteStartListDir(&remote, Str32Lit("fake-bucket/sub"), 0.0);
    remoteStartListDir(&remote, Str32Lit("fake-bucket"), REMOTE_FAKE_DELAY_SECONDS / 2);
    // NOTE: The first listing's time has passed, the second's not yet.
    Expect(!remotePollListDir(&remote, REMOTE_FAKE_DELAY_SECONDS).isFinished);
    RemoteListDirResult result = remotePollListDir(&remote, 1.0);
    Expect(result.isFinished);
    ExpectEq(result.listing.fileCount, 3);
    sysFreePages(remote.stack.memory);
}

Test(RemoteFileSourceCancel)
{
    RemoteFileSource remote = {0};
    Require(remoteCreate(&remote));
    remote.configFileName = "remote-test.conf";
    remoteStartListDir(&remote, Str32Lit("fake-bucket"), 0.0);
    remoteCancelListDir(&remote);
    Expect(!remotePollListDir(&remote, 100.0).isFinished);
    sysFreePages(remote.stack.memory);
}
