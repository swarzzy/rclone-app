// File index tests (FileIndex.c), on the mocked RemoteFileSource.

// NOTE: Static: a FileIndex is too big for the C stack.
static FileIndex g_TestFileIndex;

typedef struct TestFileIndexParts
{
    FileCache cache;
    RemoteFileSource remote;
    MemoryStack scratch;
} TestFileIndexParts;

static b32 testCreateFileIndex(TestFileIndexParts* parts)
{
    memset(&g_TestFileIndex, 0, sizeof(g_TestFileIndex));
    parts->cache = fcacheCreate(testPageSize());
    parts->scratch = mmStackReserve(Megabytes(16));
    return parts->scratch.memory && remoteCreate(&parts->remote) &&
        fiCreate(&g_TestFileIndex, &parts->cache, &parts->remote, &parts->scratch, 0.0);
}

static void testFreeFileIndex(TestFileIndexParts* parts)
{
    sysFreePages(g_TestFileIndex.textStack.memory);
    sysFreePages(parts->remote.stack.memory);
    sysFreePages(parts->scratch.memory);
    mmBlocksPurge(&parts->cache.blockAllocator);
}

static b32 testDoEntryPathsMatch(Str32* paths, u32 pathCount)
{
    if (g_TestFileIndex.entryCount != pathCount)
    {
        return 0;
    }
    for (u32 i = 0; i < pathCount; i += 1)
    {
        if (!str32Equals(g_TestFileIndex.entries[i].path, paths[i]))
        {
            return 0;
        }
    }
    return 1;
}

Test(FileIndexLoadsFromRemoteThenCache)
{
    TestFileIndexParts parts = {0};
    Require(testCreateFileIndex(&parts));
    FileIndex* index = &g_TestFileIndex;
    Expect(index->isLoading);
    ExpectEq(index->entryCount, 0);
    Expect(fiUpdate(index, &parts.scratch, REMOTE_FAKE_DELAY_SECONDS / 2));
    Expect(!fiUpdate(index, &parts.scratch, 1.0));
    Require(index->entryCount == 1);
    Expect(index->entries[0].isDir);
    Expect(str32Equals(index->entries[0].path, Str32Lit("fake-bucket")));

    // NOTE: Listing the root put fake-bucket in the cache, empty: nothing to show until its own listing.
    fiOpenDir(index, &parts.scratch, index->entries[0].path, 2.0);
    Expect(str32Equals(index->dirPath, Str32Lit("fake-bucket")));
    ExpectEq(index->entryCount, 0);
    Expect(!fiUpdate(index, &parts.scratch, 3.0));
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

    // NOTE: Back to a listed directory: the cache shows it at once, while the remote lists it again.
    fiOpenDir(index, &parts.scratch, Str32Lit("fake-bucket/sub"), 4.0);
    fiOpenDir(index, &parts.scratch, str32GetParentPath(index->dirPath), 4.0);
    Expect(str32Equals(index->dirPath, Str32Lit("fake-bucket")));
    Expect(index->isLoading);
    Expect(testDoEntryPathsMatch(bucketPaths, ArrayCount(bucketPaths)));
    Expect(!fiUpdate(index, &parts.scratch, 5.0));
    Expect(testDoEntryPathsMatch(bucketPaths, ArrayCount(bucketPaths)));
    testFreeFileIndex(&parts);
}

Test(FileIndexLeavingDirCancelsFetch)
{
    TestFileIndexParts parts = {0};
    Require(testCreateFileIndex(&parts));
    FileIndex* index = &g_TestFileIndex;
    fiOpenDir(index, &parts.scratch, Str32Lit("fake-bucket/sub"), 1.0);
    fiOpenDir(index, &parts.scratch, Str32Lit(""), 1.1);
    // NOTE: sub's listing would have finished by now; the root's not yet.
    Expect(fiUpdate(index, &parts.scratch, 1.0 + REMOTE_FAKE_DELAY_SECONDS));
    Expect(!fiUpdate(index, &parts.scratch, 2.0));
    Expect(!fcacheHasDir(&parts.cache, Str32Lit("fake-bucket/sub")));
    Expect(fcacheHasDir(&parts.cache, Str32Lit("fake-bucket")));
    Require(index->entryCount == 1);
    Expect(str32Equals(index->entries[0].path, Str32Lit("fake-bucket")));
    testFreeFileIndex(&parts);
}

Test(FileIndexSorts)
{
    TestFileIndexParts parts = {0};
    Require(testCreateFileIndex(&parts));
    FileIndex* index = &g_TestFileIndex;
    FileCacheFile files[] =
    {
        {.key = Str32Lit("d/b.txt"), .size = 30, .modifiedTime = 3},
        {.key = Str32Lit("d/A.txt"), .size = 10, .modifiedTime = 2},
        {.key = Str32Lit("d/a.txt"), .size = 20, .modifiedTime = 1},
    };
    Require(fcacheAddDir(&parts.cache, Str32Lit("d"), files, ArrayCount(files)));
    Require(fcacheAddDir(&parts.cache, Str32Lit("d/z"), 0, 0));
    Require(fcacheAddDir(&parts.cache, Str32Lit("d/Y"), 0, 0));
    fiOpenDir(index, &parts.scratch, Str32Lit("d"), 0.0);

    // NOTE: Case ignored first: Y before z, and A.txt and a.txt together, A first on the tie.
    Str32 nameAscendingPaths[] = {Str32Lit("d/Y"), Str32Lit("d/z"), Str32Lit("d/A.txt"), Str32Lit("d/a.txt"), Str32Lit("d/b.txt")};
    Expect(testDoEntryPathsMatch(nameAscendingPaths, ArrayCount(nameAscendingPaths)));
    fiSetSort(index, FileIndexSortKey_Name, 1);
    Str32 nameDescendingPaths[] = {Str32Lit("d/z"), Str32Lit("d/Y"), Str32Lit("d/b.txt"), Str32Lit("d/a.txt"), Str32Lit("d/A.txt")};
    Expect(testDoEntryPathsMatch(nameDescendingPaths, ArrayCount(nameDescendingPaths)));
    fiSetSort(index, FileIndexSortKey_Size, 0);
    Str32 sizeAscendingPaths[] = {Str32Lit("d/Y"), Str32Lit("d/z"), Str32Lit("d/A.txt"), Str32Lit("d/a.txt"), Str32Lit("d/b.txt")};
    Expect(testDoEntryPathsMatch(sizeAscendingPaths, ArrayCount(sizeAscendingPaths)));
    fiSetSort(index, FileIndexSortKey_Modified, 0);
    Str32 modifiedAscendingPaths[] = {Str32Lit("d/Y"), Str32Lit("d/z"), Str32Lit("d/a.txt"), Str32Lit("d/A.txt"), Str32Lit("d/b.txt")};
    Expect(testDoEntryPathsMatch(modifiedAscendingPaths, ArrayCount(modifiedAscendingPaths)));
    fiSetSort(index, FileIndexSortKey_Modified, 1);
    Str32 modifiedDescendingPaths[] = {Str32Lit("d/z"), Str32Lit("d/Y"), Str32Lit("d/b.txt"), Str32Lit("d/A.txt"), Str32Lit("d/a.txt")};
    Expect(testDoEntryPathsMatch(modifiedDescendingPaths, ArrayCount(modifiedDescendingPaths)));

    // NOTE: The sort stays when the directory is filled again.
    fiOpenDir(index, &parts.scratch, Str32Lit("d"), 0.0);
    Expect(testDoEntryPathsMatch(modifiedDescendingPaths, ArrayCount(modifiedDescendingPaths)));
    testFreeFileIndex(&parts);
}

Test(FileIndexKeepsWhatFits)
{
    TestFileIndexParts parts = {0};
    Require(testCreateFileIndex(&parts));
    FileIndex* index = &g_TestFileIndex;
    fiOpenDir(index, &parts.scratch, Str32Lit("fake-bucket/huge"), 1.0);
    Expect(!fiUpdate(index, &parts.scratch, 2.0));
    ExpectEq(index->dirEntryCount, 10050);
    Require(index->entryCount == FILE_INDEX_MAX_ENTRY_COUNT);
    Expect(str32Equals(index->entries[0].path, Str32Lit("fake-bucket/huge/file1.txt")));
    Expect(str32Equals(index->entries[1].path, Str32Lit("fake-bucket/huge/file10.txt")));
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
    testFreeFileIndex(&parts);
}
