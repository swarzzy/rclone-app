// File index tests (FileIndex.c), on the mocked RemoteFileSource.

// NOTE: Static: a FileIndex is too big for the C stack.
static FileIndex g_TestFileIndex;
static RemoteFileSource g_TestRemoteFileSource;

static b32 testCreateFileIndex(void)
{
    memset(&g_TestFileIndex, 0, sizeof(g_TestFileIndex));
    if (!remoteCreate(&g_TestRemoteFileSource))
    {
        return 0;
    }
    g_TestRemoteFileSource.configFileName = "remote-test.conf";
    fiCreate(&g_TestFileIndex, &g_TestRemoteFileSource, 0.0);
    return 1;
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
    Require(testCreateFileIndex());
    FileIndex* index = &g_TestFileIndex;
    Expect(index->isLoading);
    ExpectEq(index->entryCount, 0);
    Expect(fiUpdate(index, REMOTE_FAKE_DELAY_SECONDS / 2));
    Expect(!fiUpdate(index, 1.0));
    Require(index->entryCount == 1);
    Expect(index->entries[0].isDir);
    Expect(str32Equals(fiGetEntryPath(index, &index->entries[0]), Str32Lit("fake-bucket")));

    fiOpenDir(index, fiGetEntryPath(index, &index->entries[0]), 2.0);
    Expect(str32Equals(index->dirPath, Str32Lit("fake-bucket")));
    ExpectEq(index->entryCount, 0);
    Expect(!fiUpdate(index, 3.0));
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
    fiOpenDir(index, Str32Lit("fake-bucket/sub"), 4.0);
    fiOpenDir(index, str32GetParentPath(index->dirPath), 4.0);
    Expect(str32Equals(index->dirPath, Str32Lit("fake-bucket")));
    Expect(!fiUpdate(index, 5.0));
    Expect(testDoEntryPathsMatch(bucketPaths, ArrayCount(bucketPaths)));
    testFreeFileIndex();
}

Test(FileIndexLeavingDirCancelsFetch)
{
    Require(testCreateFileIndex());
    FileIndex* index = &g_TestFileIndex;
    fiOpenDir(index, Str32Lit("fake-bucket/sub"), 1.0);
    fiOpenDir(index, Str32Lit(""), 1.1);
    // NOTE: sub's listing would have finished by now; the root's not yet.
    Expect(fiUpdate(index, 1.0 + REMOTE_FAKE_DELAY_SECONDS));
    ExpectEq(index->entryCount, 0);
    Expect(!fiUpdate(index, 2.0));
    Require(index->entryCount == 1);
    Expect(str32Equals(fiGetEntryPath(index, &index->entries[0]), Str32Lit("fake-bucket")));
    testFreeFileIndex();
}

Test(FileIndexSorts)
{
    Require(testCreateFileIndex());
    FileIndex* index = &g_TestFileIndex;
    fiOpenDir(index, Str32Lit("fake-bucket"), 0.0);
    Expect(!fiUpdate(index, 1.0));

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
    fiOpenDir(index, Str32Lit("fake-bucket"), 2.0);
    Expect(!fiUpdate(index, 3.0));
    ExpectEq(index->sortKey, FileIndexSortKey_Modified);
    Expect(testDoEntryPathsMatch(nameAscendingPaths, ArrayCount(nameAscendingPaths)));
    testFreeFileIndex();
}

Test(FileIndexKeepsWhatFits)
{
    Require(testCreateFileIndex());
    FileIndex* index = &g_TestFileIndex;
    fiOpenDir(index, Str32Lit("fake-bucket/huge"), 1.0);
    Expect(!fiUpdate(index, 2.0));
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
    Require(testCreateFileIndex());
    FileIndex* index = &g_TestFileIndex;
    fiOpenDir(index, Str32Lit("fake-bucket"), 1.0);
    Str32 firstEntryPath = Str32Lit("fake-bucket/huge");
    // NOTE: Leave room for exactly one path without enlarging the mocked listing.
    index->pathTextUsedLength = FILE_INDEX_PATH_TEXT_LENGTH - (u32)firstEntryPath.size;
    Expect(!fiUpdate(index, 2.0));
    ExpectEq(index->dirEntryCount, 6);
    ExpectEq(index->pathTextUsedLength, FILE_INDEX_PATH_TEXT_LENGTH);
    Expect(testDoEntryPathsMatch(&firstEntryPath, 1));
    testFreeFileIndex();
}
