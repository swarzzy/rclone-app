// File index tests (FileIndex.c), on the rclone stub in RemoteFileSourceTests.c.

// NOTE: Static: a FileIndex is too big for the C stack.
static FileIndex g_TestFileIndex;
static TestRemote g_TestFileIndexRemote;

static void testCreateFileIndex(void)
{
    memset(&g_TestFileIndex, 0, sizeof(g_TestFileIndex));
    MemoryStack stack = mmStackReserve(Megabytes(64));
    testCreateRemote(&g_TestFileIndexRemote, stack);
    fiCreate(&g_TestFileIndex, &g_TestFileIndexRemote.source);
}

static void testFreeFileIndex(void)
{
    testFreeRemote(&g_TestFileIndexRemote);
}

// NOTE: Updates until the listing finished; the stub finishes it within a few polls.
static void testUpdateFileIndex(void)
{
    b32 isLoading = 1;
    for (u32 i = 0; i < 10 && isLoading; i += 1)
    {
        isLoading = fiUpdate(&g_TestFileIndex);
    }
    Expect(!g_TestFileIndex.isLoading);
}

static b32 testDoEntryPathsMatch(Str32* paths, u32 pathCount)
{
    if (g_TestFileIndex.entryCount != pathCount)
    {
        return 0;
    }
    for (u32 i = 0; i < pathCount; i += 1)
    {
        Str32 entryPath = fiGetEntryPath(&g_TestFileIndex, &g_TestFileIndex.entries[i]);
        if (!str32Equals(entryPath, paths[i]))
        {
            return 0;
        }
    }
    return 1;
}

Test(FileIndexLoadsFromRemote)
{
    testCreateFileIndex();
    FileIndex* index = &g_TestFileIndex;
    g_RcloneStub.unfinishedPollCount = 1;
    fiOpenRoot(index, Str32Lit(""));
    Expect(index->isLoading);
    ExpectEq(index->entryCount, 0);
    Expect(fiUpdate(index));
    Expect(!fiUpdate(index));
    Str32 bucketNames[] = {Str32Lit("fake-bucket"), Str32Lit("other-bucket")};
    Require(testDoEntryPathsMatch(bucketNames, ArrayCount(bucketNames)));
    Expect(index->entries[0].isDir);

    Str32 bucketPath = fiGetEntryPath(index, &index->entries[0]);
    fiOpenDir(index, bucketPath);
    Expect(str32Equals(index->dirPath, Str32Lit("fake-bucket")));
    ExpectEq(index->entryCount, 0);
    testUpdateFileIndex();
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
    ExpectEq(index->entries[4].size, 2000);
    ExpectEq(index->entries[4].modifiedTimeSeconds, TEST_STUB_MODIFIED_TIME);

    // NOTE: The parent path points into dirPath, at the start of pathText, where fiOpenDir moves it.
    fiOpenDir(index, Str32Lit("fake-bucket/sub"));
    Str32 parentPath = str32GetParentPath(index->dirPath);
    fiOpenDir(index, parentPath);
    Expect(str32Equals(index->dirPath, Str32Lit("fake-bucket")));
    testUpdateFileIndex();
    Expect(testDoEntryPathsMatch(bucketPaths, ArrayCount(bucketPaths)));
    testFreeFileIndex();
}

Test(FileIndexOpensBucketRoot)
{
    testCreateFileIndex();
    FileIndex* index = &g_TestFileIndex;
    fiOpenRoot(index, Str32Lit("fake-bucket"));
    ExpectEq(index->rootPathLength, 11);
    testUpdateFileIndex();
    ExpectEq(index->entryCount, 6);
    fiOpenDir(index, Str32Lit("fake-bucket/sub"));
    ExpectEq(index->rootPathLength, 11);
    // NOTE: many has no .dir.
    fiOpenDir(index, Str32Lit("fake-bucket/many"));
    testUpdateFileIndex();
    Expect(!index->hasDirMarker && index->entryCount == 2);
    testFreeFileIndex();
}

Test(FileIndexLeavingDirCancelsFetch)
{
    testCreateFileIndex();
    FileIndex* index = &g_TestFileIndex;
    g_RcloneStub.unfinishedPollCount = 1;
    fiOpenRoot(index, Str32Lit("fake-bucket"));
    fiOpenDir(index, Str32Lit("fake-bucket/sub"));
    i64 subJobId = g_RcloneStub.runningJobId;
    fiOpenDir(index, Str32Lit(""));
    ExpectEq(g_RcloneStub.stoppedJobId, subJobId);
    Expect(fiUpdate(index));
    ExpectEq(index->entryCount, 0);
    Expect(!fiUpdate(index));
    Require(index->entryCount == 2);
    Expect(str32Equals(fiGetEntryPath(index, &index->entries[0]), Str32Lit("fake-bucket")));
    testFreeFileIndex();
}

Test(FileIndexCloseStopsFetch)
{
    testCreateFileIndex();
    FileIndex* index = &g_TestFileIndex;
    g_RcloneStub.unfinishedPollCount = 1;
    fiOpenRoot(index, Str32Lit("fake-bucket"));
    i64 jobId = g_RcloneStub.runningJobId;
    fiClose(index);
    ExpectEq(g_RcloneStub.stoppedJobId, jobId);
    Expect(!fiUpdate(index));
    ExpectEq(index->entryCount, 0);
    ExpectEq(index->dirPath.size, 0);
    testFreeFileIndex();
}

Test(FileIndexKeepsError)
{
    testCreateFileIndex();
    FileIndex* index = &g_TestFileIndex;
    g_RcloneStub.error = "directory not found";
    fiOpenRoot(index, Str32Lit("no-bucket"));
    testUpdateFileIndex();
    Expect(str32Equals(index->error, Str32Lit("directory not found")));
    ExpectEq(index->entryCount, 0);
    g_RcloneStub.error = 0;
    fiOpenDir(index, index->dirPath);
    ExpectEq(index->error.size, 0);
    testUpdateFileIndex();
    ExpectEq(index->error.size, 0);
    testFreeFileIndex();
}

Test(FileIndexSorts)
{
    testCreateFileIndex();
    FileIndex* index = &g_TestFileIndex;
    fiOpenRoot(index, Str32Lit("fake-bucket"));
    testUpdateFileIndex();

    // NOTE: Case ignored: a&b.txt before B.txt before empty.txt. Sizes: empty 0, a&b 5, B 2000.
    Str32 nameAscendingPaths[] =
    {
        Str32Lit("fake-bucket/huge"), Str32Lit("fake-bucket/many"), Str32Lit("fake-bucket/sub"),
        Str32Lit("fake-bucket/a&b.txt"), Str32Lit("fake-bucket/B.txt"), Str32Lit("fake-bucket/empty.txt"),
    };
    Expect(testDoEntryPathsMatch(nameAscendingPaths, ArrayCount(nameAscendingPaths)));
    Expect(index->hasDirMarker);
    // NOTE: The selection moves with its entry: B.txt.
    index->entries[4].isSelected = 1;
    fiSetSort(index, FileIndexSortKey_Name, 1);
    Expect(index->entries[4].isSelected && !index->entries[3].isSelected);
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
    // NOTE: Stub times tie. Make B older and empty newer to test the primary sort key.
    index->entries[5].modifiedTimeSeconds -= 1;
    index->entries[3].modifiedTimeSeconds += 1;
    fiSetSort(index, FileIndexSortKey_Modified, 0);
    Str32 modifiedAscendingPaths[] =
    {
        Str32Lit("fake-bucket/huge"), Str32Lit("fake-bucket/many"), Str32Lit("fake-bucket/sub"),
        Str32Lit("fake-bucket/B.txt"), Str32Lit("fake-bucket/a&b.txt"), Str32Lit("fake-bucket/empty.txt"),
    };
    Expect(testDoEntryPathsMatch(modifiedAscendingPaths, ArrayCount(modifiedAscendingPaths)));

    // NOTE: The sort stays. Reloading restores the tie, broken by name, and drops the selection.
    fiOpenDir(index, Str32Lit("fake-bucket"));
    testUpdateFileIndex();
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        Expect(!index->entries[i].isSelected);
    }
    ExpectEq(index->sortKey, FileIndexSortKey_Modified);
    Expect(testDoEntryPathsMatch(nameAscendingPaths, ArrayCount(nameAscendingPaths)));
    testFreeFileIndex();
}

Test(FileIndexKeepsWhatFits)
{
    testCreateFileIndex();
    FileIndex* index = &g_TestFileIndex;
    fiOpenRoot(index, Str32Lit("fake-bucket/huge"));
    testUpdateFileIndex();
    ExpectEq(index->dirEntryCount, TEST_STUB_HUGE_COUNT);
    Require(index->entryCount == FILE_INDEX_MAX_ENTRY_COUNT);
    Expect(str32Equals(fiGetEntryPath(index, &index->entries[0]), Str32Lit("fake-bucket/huge/file1.txt")));
    Expect(str32Equals(fiGetEntryPath(index, &index->entries[1]), Str32Lit("fake-bucket/huge/file10.txt")));
    fiSetSort(index, FileIndexSortKey_Size, 1);
    u32 unsortedCount = 0;
    for (u32 i = 0; i + 1 < index->entryCount; i += 1)
    {
        i32 order = fiCompareEntries(index, &index->entries[i], &index->entries[i + 1]);
        if (order > 0)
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
    testCreateFileIndex();
    FileIndex* index = &g_TestFileIndex;
    fiOpenRoot(index, Str32Lit("fake-bucket"));
    Str32 firstEntryPath = Str32Lit("fake-bucket/many");
    // NOTE: Leave room for exactly one path: the listing's first, many.
    index->pathTextUsedLength = (u32)ArrayCount(index->pathText) - (u32)firstEntryPath.size;
    testUpdateFileIndex();
    ExpectEq(index->dirEntryCount, 6);
    ExpectEq(index->pathTextUsedLength, ArrayCount(index->pathText));
    Expect(testDoEntryPathsMatch(&firstEntryPath, 1));
    testFreeFileIndex();
}
