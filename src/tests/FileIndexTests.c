// File index tests (FileIndex.c), on the mocked RemoteFileSource.

// NOTE: Static: a FileIndex is too big for the C stack.
static FileIndex g_TestFileIndex;
static RemoteFileSource g_TestRemoteFileSource;

static void testCreateFileIndex(MemoryStack remoteStack)
{
    memset(&g_TestFileIndex, 0, sizeof(g_TestFileIndex));
    remoteCreate(&g_TestRemoteFileSource, remoteStack);
    g_TestRemoteFileSource.configFileName = "remote-test.conf";
    g_TestSeconds = 0.0;
    fiCreate(&g_TestFileIndex, &g_TestRemoteFileSource);
}

static void testFreeFileIndex(void)
{
    sysFreePages(g_TestRemoteFileSource.stack.memory);
}

static b32 testDoEntryPathsMatch(Str32* paths, u32 pathCount)
{
    if (g_TestFileIndex.entryCount != pathCount)
    {
        return 0;
    }
    for (u32 i = 0; i < pathCount; i += 1)
    {
        if (!str32Equals(fiGetEntryPath(&g_TestFileIndex, &g_TestFileIndex.entries[i]), paths[i]))
        {
            return 0;
        }
    }
    return 1;
}

Test(FileIndexLoadsFromRemote)
{
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    testCreateFileIndex(remoteStack);
    FileIndex* index = &g_TestFileIndex;
    Expect(index->isLoading);
    ExpectEq(index->entryCount, 0);
    g_TestSeconds = REMOTE_FAKE_DELAY_SECONDS / 2;
    Expect(fiUpdate(index));
    g_TestSeconds = 1.0;
    Expect(!fiUpdate(index));
    Require(index->entryCount == 1);
    Expect(index->entries[0].isDir);
    Expect(str32Equals(fiGetEntryPath(index, &index->entries[0]), Str32Lit("fake-bucket")));

    g_TestSeconds = 2.0;
    fiOpenDir(index, fiGetEntryPath(index, &index->entries[0]));
    Expect(str32Equals(index->dirPath, Str32Lit("fake-bucket")));
    ExpectEq(index->entryCount, 0);
    g_TestSeconds = 3.0;
    Expect(!fiUpdate(index));
    Str32 bucketPaths[] =
    {
        Str32Lit("fake-bucket/huge"),
        Str32Lit("fake-bucket/many"),
        Str32Lit("fake-bucket/sub"),
        Str32Lit("fake-bucket/a&b.txt"),
        Str32Lit("fake-bucket/B.txt"),
        Str32Lit("fake-bucket/empty.txt"),
    };
    Expect(testDoEntryPathsMatch(bucketPaths, ArrayCount(bucketPaths)));
    ExpectEq(index->dirEntryCount, 6);

    // NOTE: The parent path points into dirPath, at the start of pathText, where fiOpenDir moves it.
    g_TestSeconds = 4.0;
    fiOpenDir(index, Str32Lit("fake-bucket/sub"));
    fiOpenDir(index, str32GetParentPath(index->dirPath));
    Expect(str32Equals(index->dirPath, Str32Lit("fake-bucket")));
    g_TestSeconds = 5.0;
    Expect(!fiUpdate(index));
    Expect(testDoEntryPathsMatch(bucketPaths, ArrayCount(bucketPaths)));
    testFreeFileIndex();
}

Test(FileIndexLeavingDirCancelsFetch)
{
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    testCreateFileIndex(remoteStack);
    FileIndex* index = &g_TestFileIndex;
    g_TestSeconds = 1.0;
    fiOpenDir(index, Str32Lit("fake-bucket/sub"));
    g_TestSeconds = 1.1;
    fiOpenDir(index, Str32Lit(""));
    // NOTE: sub's listing would have finished by now; the root's not yet.
    g_TestSeconds = 1.0 + REMOTE_FAKE_DELAY_SECONDS;
    Expect(fiUpdate(index));
    ExpectEq(index->entryCount, 0);
    g_TestSeconds = 2.0;
    Expect(!fiUpdate(index));
    Require(index->entryCount == 1);
    Expect(str32Equals(fiGetEntryPath(index, &index->entries[0]), Str32Lit("fake-bucket")));
    testFreeFileIndex();
}

Test(FileIndexSorts)
{
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    testCreateFileIndex(remoteStack);
    FileIndex* index = &g_TestFileIndex;
    g_TestSeconds = 0.0;
    fiOpenDir(index, Str32Lit("fake-bucket"));
    g_TestSeconds = 1.0;
    Expect(!fiUpdate(index));

    // NOTE: Case ignored: a&b.txt before B.txt before empty.txt. Sizes: empty 0, a&b 5, B 2000.
    Str32 nameAscendingPaths[] =
    {
        Str32Lit("fake-bucket/huge"), Str32Lit("fake-bucket/many"), Str32Lit("fake-bucket/sub"),
        Str32Lit("fake-bucket/a&b.txt"), Str32Lit("fake-bucket/B.txt"), Str32Lit("fake-bucket/empty.txt"),
    };
    Expect(testDoEntryPathsMatch(nameAscendingPaths, ArrayCount(nameAscendingPaths)));
    fiSetSort(index, FileIndexSortKey_Name, 1);
    Str32 nameDescendingPaths[] =
    {
        Str32Lit("fake-bucket/sub"), Str32Lit("fake-bucket/many"), Str32Lit("fake-bucket/huge"),
        Str32Lit("fake-bucket/empty.txt"), Str32Lit("fake-bucket/B.txt"), Str32Lit("fake-bucket/a&b.txt"),
    };
    Expect(testDoEntryPathsMatch(nameDescendingPaths, ArrayCount(nameDescendingPaths)));
    fiSetSort(index, FileIndexSortKey_Size, 0);
    Str32 sizeAscendingPaths[] =
    {
        Str32Lit("fake-bucket/huge"), Str32Lit("fake-bucket/many"), Str32Lit("fake-bucket/sub"),
        Str32Lit("fake-bucket/empty.txt"), Str32Lit("fake-bucket/a&b.txt"), Str32Lit("fake-bucket/B.txt"),
    };
    Require(testDoEntryPathsMatch(sizeAscendingPaths, ArrayCount(sizeAscendingPaths)));
    // NOTE: Fixture times tie. Make B older and empty newer to test the primary sort key.
    index->entries[5].modifiedTime -= 1;
    index->entries[3].modifiedTime += 1;
    fiSetSort(index, FileIndexSortKey_Modified, 0);
    Str32 modifiedAscendingPaths[] =
    {
        Str32Lit("fake-bucket/huge"), Str32Lit("fake-bucket/many"), Str32Lit("fake-bucket/sub"),
        Str32Lit("fake-bucket/B.txt"), Str32Lit("fake-bucket/a&b.txt"), Str32Lit("fake-bucket/empty.txt"),
    };
    Expect(testDoEntryPathsMatch(modifiedAscendingPaths, ArrayCount(modifiedAscendingPaths)));

    // NOTE: The sort stays. Reloading restores the tie, broken by name.
    g_TestSeconds = 2.0;
    fiOpenDir(index, Str32Lit("fake-bucket"));
    g_TestSeconds = 3.0;
    Expect(!fiUpdate(index));
    ExpectEq(index->sortKey, FileIndexSortKey_Modified);
    Expect(testDoEntryPathsMatch(nameAscendingPaths, ArrayCount(nameAscendingPaths)));
    testFreeFileIndex();
}

Test(FileIndexKeepsWhatFits)
{
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    testCreateFileIndex(remoteStack);
    FileIndex* index = &g_TestFileIndex;
    g_TestSeconds = 1.0;
    fiOpenDir(index, Str32Lit("fake-bucket/huge"));
    g_TestSeconds = 2.0;
    Expect(!fiUpdate(index));
    ExpectEq(index->dirEntryCount, 10050);
    Require(index->entryCount == FILE_INDEX_MAX_ENTRY_COUNT);
    Expect(str32Equals(fiGetEntryPath(index, &index->entries[0]), Str32Lit("fake-bucket/huge/file1.txt")));
    Expect(str32Equals(fiGetEntryPath(index, &index->entries[1]), Str32Lit("fake-bucket/huge/file10.txt")));
    fiSetSort(index, FileIndexSortKey_Size, 1);
    u32 unsortedCount = 0;
    for (u32 i = 0; i + 1 < index->entryCount; i += 1)
    {
        if (fiCompareEntries(index, &index->entries[i], &index->entries[i + 1]) > 0)
        {
            unsortedCount += 1;
        }
    }
    ExpectEq(unsortedCount, 0);
    Expect(index->entries[0].size >= index->entries[index->entryCount - 1].size);
    testFreeFileIndex();
}

Test(FileIndexKeepsPathsThatFit)
{
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    Require(remoteStack.memory);
    testCreateFileIndex(remoteStack);
    FileIndex* index = &g_TestFileIndex;
    g_TestSeconds = 1.0;
    fiOpenDir(index, Str32Lit("fake-bucket"));
    Str32 firstEntryPath = Str32Lit("fake-bucket/huge");
    // NOTE: Leave room for exactly one path without enlarging the mocked listing.
    index->pathTextUsedLength = (u32)ArrayCount(index->pathText) - (u32)firstEntryPath.size;
    g_TestSeconds = 2.0;
    Expect(!fiUpdate(index));
    ExpectEq(index->dirEntryCount, 6);
    ExpectEq(index->pathTextUsedLength, ArrayCount(index->pathText));
    Expect(testDoEntryPathsMatch(&firstEntryPath, 1));
    testFreeFileIndex();
}
