// Remote file source tests (RemoteFileSource.c, mocked).

Test(RemoteFileSourceListsAfterDelay)
{
    RemoteFileSource remote = {0};
    Require(remoteCreate(&remote));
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
    sysFreePages(remote.stack.memory);
}

Test(RemoteFileSourceNewFetchReplacesOld)
{
    RemoteFileSource remote = {0};
    Require(remoteCreate(&remote));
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
    remoteStartListDir(&remote, Str32Lit("fake-bucket"), 0.0);
    remoteCancelListDir(&remote);
    Expect(!remotePollListDir(&remote, 100.0).isFinished);
    sysFreePages(remote.stack.memory);
}
