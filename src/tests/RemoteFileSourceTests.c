// Remote file source tests (RemoteFileSource.c, mocked).

// NOTE: Each test has its own root and config beside the test exe.
typedef struct TestRemote
{
    RemoteFileSource source;
    u8 memory[Kilobytes(8)];
    char configFileName[64];
    wchar_t configPath[MAX_PATH];
    wchar_t rootPath[MAX_PATH];
} TestRemote;

static b32 testCreateRemote(TestRemote* remote, const char* testName)
{
    wchar_t exePath[MAX_PATH];
    DWORD length = GetModuleFileNameW(0, exePath, ArrayCount(exePath));
    if (!length || length == ArrayCount(exePath))
    {
        return 0;
    }
    wcsrchr(exePath, L'\\')[1] = 0;
    DWORD processId = GetCurrentProcessId();
    snprintf(remote->configFileName, sizeof(remote->configFileName), "remote-%lu-%s.conf", processId, testName);
    swprintf(remote->configPath, MAX_PATH, L"%ls%hs", exePath, remote->configFileName);
    swprintf(remote->rootPath, MAX_PATH, L"%lstest café %lu-%hs", exePath, processId, testName);
    if (!CreateDirectoryW(remote->rootPath, 0))
    {
        return 0;
    }
    FILE* config = _wfopen(remote->configPath, L"wb");
    if (!config)
    {
        Expect(RemoveDirectoryW(remote->rootPath));
        return 0;
    }
    fprintf(config, "test café %lu-%s\r\n0.75\r\n", processId, testName);
    fclose(config);
    MemoryStack remoteStack = mmStackCreate(remote->memory, sizeof(remote->memory));
    remoteCreate(&remote->source, remoteStack, remote->configFileName);
    g_TestSeconds = 0.0;
    return 1;
}

static void testRemoveRemote(TestRemote* remote)
{
    Expect(RemoveDirectoryW(remote->rootPath));
    Expect(DeleteFileW(remote->configPath));
}

static RemoteListDirResult testListRemoteDir(RemoteFileSource* source, Str32 dirPath)
{
    remoteStartListDir(source, dirPath);
    g_TestSeconds += 1.0;
    return remotePollListDir(source);
}

Test(RemoteFileSourceDisk)
{
    TestRemote remote = {0};
    Require(testCreateRemote(&remote, __func__));
    wchar_t rootFilePath[MAX_PATH];
    wchar_t dirPath[MAX_PATH];
    wchar_t childPath[MAX_PATH];
    wchar_t filePath[MAX_PATH];
    swprintf(rootFilePath, MAX_PATH, L"%ls\\empty.txt", remote.rootPath);
    swprintf(dirPath, MAX_PATH, L"%ls\\café", remote.rootPath);
    swprintf(childPath, MAX_PATH, L"%ls\\empty", dirPath);
    swprintf(filePath, MAX_PATH, L"%ls\\文😀.txt", dirPath);
    FILE* rootFile = _wfopen(rootFilePath, L"wb");
    if (!Expect(rootFile))
    {
        goto removeRemote;
    }
    fclose(rootFile);
    if (!Expect(CreateDirectoryW(dirPath, 0)))
    {
        goto removeRootFile;
    }
    if (!Expect(CreateDirectoryW(childPath, 0)))
    {
        goto removeDir;
    }
    HANDLE file = CreateFileW(filePath, GENERIC_WRITE, 0, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, 0);
    if (!Expect(file != INVALID_HANDLE_VALUE))
    {
        goto removeChildDir;
    }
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
    g_TestSeconds = 1.0;
    remoteStartListDir(source, Str32Lit(""));
    g_TestSeconds = 1.74;
    Expect(!remotePollListDir(source).isFinished);
    g_TestSeconds = 1.75;
    RemoteListDirResult result = remotePollListDir(source);
    Expect(result.isFinished && !result.hasFailed);
    if (ExpectEq(result.listing.fileCount, 1))
    {
        Expect(str32Equals(result.listing.files[0].key, Str32Lit("empty.txt")));
        ExpectEq(result.listing.files[0].size, 0);
    }
    if (ExpectEq(result.listing.childDirCount, 1))
    {
        Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("café")));
        result = testListRemoteDir(source, result.listing.childDirNames[0]);
        Expect(result.isFinished && !result.hasFailed);
        if (ExpectEq(result.listing.fileCount, 1))
        {
            RemoteFile* entry = result.listing.files;
            Expect(str32Equals(entry->key, Str32Lit("café/文😀.txt")));
            ExpectEq(entry->size, 5);
            const i64 UNIX_SECONDS_AT_START_OF_2024 = 1704067200;
            ExpectEq(entry->modifiedTime, UNIX_SECONDS_AT_START_OF_2024);
        }
        if (ExpectEq(result.listing.childDirCount, 1))
        {
            Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("café/empty")));
        }
    }
    result = testListRemoteDir(source, Str32Lit("café/empty"));
    Expect(result.isFinished && !result.hasFailed);
    ExpectEq(result.listing.childDirCount, 0);
    ExpectEq(result.listing.fileCount, 0);
    Expect(testListRemoteDir(source, Str32Lit("empty.txt")).hasFailed);

    Expect(DeleteFileW(filePath));
removeChildDir:
    Expect(RemoveDirectoryW(childPath));
removeDir:
    Expect(RemoveDirectoryW(dirPath));
removeRootFile:
    Expect(DeleteFileW(rootFilePath));
removeRemote:
    testRemoveRemote(&remote);
}

Test(RemoteFileSourceVirtualDir)
{
    TestRemote remote = {0};
    Require(testCreateRemote(&remote, __func__));
    wchar_t fixturePath[MAX_PATH];
    swprintf(fixturePath, MAX_PATH, L"%ls\\any name.virtual_dir", remote.rootPath);
    FILE* fixture = _wfopen(fixturePath, L"wb");
    if (!Expect(fixture))
    {
        testRemoveRemote(&remote);
        return;
    }
    fputs("7 a/b/sub/x\n23 count=3 a/b/café{n} {n}.txt\r\n0 a/b/sub/y\n5 a/bb/other\n", fixture);
    fclose(fixture);

    RemoteFileSource* source = &remote.source;
    RemoteListDirResult result = testListRemoteDir(source, Str32Lit(""));
    Expect(result.isFinished && !result.hasFailed);
    ExpectEq(result.listing.fileCount, 0);
    if (ExpectEq(result.listing.childDirCount, 1))
    {
        Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("a")));
    }
    result = testListRemoteDir(source, Str32Lit("a/b"));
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
        ExpectEq(result.listing.files[0].modifiedTime, REMOTE_FIXTURE_MODIFIED_TIME);
        ExpectEq(result.listing.files[2].modifiedTime, REMOTE_FIXTURE_MODIFIED_TIME);
    }
    Expect(DeleteFileW(fixturePath));
    testRemoveRemote(&remote);
}

Test(RemoteFileSourceFailures)
{
    TestRemote remote = {0};
    Require(testCreateRemote(&remote, __func__));
    RemoteFileSource* source = &remote.source;
    RemoteListDirResult result = testListRemoteDir(source, Str32Lit("missing"));
    Expect(result.isFinished && result.hasFailed);
    Expect(testListRemoteDir(source, Str32Lit("..")).hasFailed);

    wchar_t fixturePath[MAX_PATH];
    swprintf(fixturePath, MAX_PATH, L"%ls\\broken.virtual_dir", remote.rootPath);
    HANDLE lockedFile = CreateFileW(fixturePath, GENERIC_WRITE, 0, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, 0);
    if (!Expect(lockedFile != INVALID_HANDLE_VALUE))
    {
        testRemoveRemote(&remote);
        return;
    }
    Expect(testListRemoteDir(source, Str32Lit("")).hasFailed);
    CloseHandle(lockedFile);
    FILE* fixture = _wfopen(fixturePath, L"wb");
    if (Expect(fixture))
    {
        fputs("4 a/b\n5 count=2 a/b\n", fixture);
        fclose(fixture);
        result = testListRemoteDir(source, Str32Lit("a"));
        Expect(result.isFinished && result.hasFailed);
        ExpectEq(result.listing.fileCount, 0);
    }
    Expect(DeleteFileW(fixturePath));

    Expect(RemoveDirectoryW(remote.rootPath));
    Expect(testListRemoteDir(source, Str32Lit("")).hasFailed);
    Expect(DeleteFileW(remote.configPath));
    Expect(testListRemoteDir(source, Str32Lit("")).hasFailed);
}

Test(RemoteFileSourceReusesCallerStack)
{
    u8 memory[Kilobytes(8)];
    MemoryStack remoteStack = mmStackCreate(memory, sizeof(memory));
    uptr reserveCalls = g_TestPageReserveCalls;
    RemoteFileSource remote = {0};
    remoteCreate(&remote, remoteStack, "remote-test.conf");
    g_TestSeconds = 0.0;

    // NOTE: The 300 files overflow this stack. The next listing must start with the whole stack again.
    RemoteListDirResult result = testListRemoteDir(&remote, Str32Lit("fake-bucket/many"));
    Expect(result.isFinished && result.hasFailed);
    ExpectEq(result.listing.fileCount, 0);
    result = testListRemoteDir(&remote, Str32Lit("fake-bucket"));
    Expect(result.isFinished && !result.hasFailed);
    ExpectEq(result.listing.fileCount, 3);
    ExpectEq(result.listing.childDirCount, 3);
    ExpectEq(g_TestPageReserveCalls, reserveCalls);
}

Test(RemoteFileSourceListsAfterDelay)
{
    RemoteFileSource remote = {0};
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    remoteCreate(&remote, remoteStack, "remote-test.conf");
    g_TestSeconds = 2.0;
    remoteStartListDir(&remote, Str32Lit("fake-bucket"));
    g_TestSeconds = 2.0 + REMOTE_FAKE_DELAY_SECONDS / 2;
    Expect(!remotePollListDir(&remote).isFinished);

    g_TestSeconds = 2.0 + REMOTE_FAKE_DELAY_SECONDS;
    RemoteListDirResult result = remotePollListDir(&remote);
    Expect(result.isFinished);
    Expect(!result.hasFailed);
    Require(result.listing.childDirCount == 3);
    Expect(str32Equals(result.listing.childDirNames[0], Str32Lit("fake-bucket/huge")));
    Require(result.listing.fileCount == 3);
    Expect(str32Equals(result.listing.files[0].key, Str32Lit("fake-bucket/a&b.txt")));
    ExpectEq(result.listing.files[0].size, 5);
    // NOTE: A result comes once.
    g_TestSeconds = 20.0;
    Expect(!remotePollListDir(&remote).isFinished);

    g_TestSeconds = 30.0;
    remoteStartListDir(&remote, Str32Lit("fake-bucket/many"));
    g_TestSeconds = 31.0;
    result = remotePollListDir(&remote);
    Require(result.listing.fileCount == 300);
    Expect(str32Equals(result.listing.files[299].key, Str32Lit("fake-bucket/many/file300.txt")));
    const uptr LAST_GENERATED_FILE_SIZE = 67784;
    ExpectEq(result.listing.files[299].size, LAST_GENERATED_FILE_SIZE);
    sysFreePages(remote.stack.memory);
}

Test(RemoteFileSourceNewFetchReplacesOld)
{
    RemoteFileSource remote = {0};
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    remoteCreate(&remote, remoteStack, "remote-test.conf");
    g_TestSeconds = 0.0;
    remoteStartListDir(&remote, Str32Lit("fake-bucket/sub"));
    g_TestSeconds = REMOTE_FAKE_DELAY_SECONDS / 2;
    remoteStartListDir(&remote, Str32Lit("fake-bucket"));
    // NOTE: The first listing's time has passed, the second's not yet.
    g_TestSeconds = REMOTE_FAKE_DELAY_SECONDS;
    Expect(!remotePollListDir(&remote).isFinished);
    g_TestSeconds = 1.0;
    RemoteListDirResult result = remotePollListDir(&remote);
    Expect(result.isFinished);
    ExpectEq(result.listing.fileCount, 3);
    sysFreePages(remote.stack.memory);
}

Test(RemoteFileSourceCancel)
{
    RemoteFileSource remote = {0};
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    remoteCreate(&remote, remoteStack, "remote-test.conf");
    g_TestSeconds = 0.0;
    remoteStartListDir(&remote, Str32Lit("fake-bucket"));
    remoteCancelListDir(&remote);
    g_TestSeconds = 100.0;
    Expect(!remotePollListDir(&remote).isFinished);
    sysFreePages(remote.stack.memory);
}
