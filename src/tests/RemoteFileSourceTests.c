// Remote file source tests (RemoteFileSource.c, mocked).

Test(RemoteFileSourceListsAfterDelay)
{
    RemoteFileSource remote = {0};
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    remoteCreate(&remote, remoteStack);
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
    sysFreePages(remote.stack.memory);
}

Test(RemoteFileSourceNewFetchReplacesOld)
{
    RemoteFileSource remote = {0};
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    remoteCreate(&remote, remoteStack);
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
    remoteCreate(&remote, remoteStack);
    g_TestSeconds = 0.0;
    remoteStartListDir(&remote, Str32Lit("fake-bucket"));
    remoteCancelListDir(&remote);
    g_TestSeconds = 100.0;
    Expect(!remotePollListDir(&remote).isFinished);
    sysFreePages(remote.stack.memory);
}
