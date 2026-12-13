// File cache tests (FileCache.c).

static b32 testDoesListingHaveChildDir(FileCacheListing* listing, Str32 dirName)
{
    for (u32 i = 0; i < listing->childDirCount; i += 1)
    {
        if (str32Equals(listing->childDirNames[i], dirName))
        {
            return 1;
        }
    }
    return 0;
}

Test(FileCacheAddAndList)
{
    _Alignas(16) u8 buffer[4096];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    FileCache fileCache = fcacheCreate(testPageSize());
    FileCacheFile files[] =
    {
        {.key = Str32Lit("b/a.txt"), .size = 5, .modifiedTime = 1700000000},
        {.key = Str32Lit("b/café.bin"), .size = 40, .modifiedTime = 1700000001},
    };
    Require(fcacheAddDir(&fileCache, Str32Lit("b"), files, ArrayCount(files)));
    Require(fcacheAddDir(&fileCache, Str32Lit("b/sub"), 0, 0));
    Require(fcacheAddDir(&fileCache, Str32Lit("b/sub/deep"), 0, 0));
    Require(fcacheAddDir(&fileCache, Str32Lit("bc"), 0, 0));
    // NOTE: One block per directory, even an empty one.
    ExpectEq(fileCache.blockAllocator.blockCount, 4);

    FileCacheListing rootListing = fcacheListDir(&fileCache, &stack, Str32Lit(""));
    ExpectEq(rootListing.fileCount, 0);
    ExpectEq(rootListing.childDirCount, 2);
    Expect(testDoesListingHaveChildDir(&rootListing, Str32Lit("b")));
    Expect(testDoesListingHaveChildDir(&rootListing, Str32Lit("bc")));

    FileCacheListing bListing = fcacheListDir(&fileCache, &stack, Str32Lit("b"));
    ExpectEq(bListing.childDirCount, 1);
    Expect(testDoesListingHaveChildDir(&bListing, Str32Lit("b/sub")));
    Require(bListing.fileCount == 2);
    Expect(str32Equals(bListing.files[0].key, Str32Lit("b/a.txt")));
    ExpectEq(bListing.files[0].size, 5);
    ExpectEq(bListing.files[0].modifiedTime, 1700000000);
    Expect(str32Equals(bListing.files[1].key, Str32Lit("b/café.bin")));
    ExpectEq(bListing.files[1].size, 40);
    ExpectEq(bListing.files[1].modifiedTime, 1700000001);

    FileCacheListing subListing = fcacheListDir(&fileCache, &stack, Str32Lit("b/sub"));
    ExpectEq(subListing.fileCount, 0);
    ExpectEq(subListing.childDirCount, 1);
    Expect(testDoesListingHaveChildDir(&subListing, Str32Lit("b/sub/deep")));

    Expect(fcacheHasDir(&fileCache, Str32Lit("b/sub")));
    Expect(!fcacheHasDir(&fileCache, Str32Lit("nope")));
    FileCacheListing missingListing = fcacheListDir(&fileCache, &stack, Str32Lit("nope"));
    ExpectEq(missingListing.childDirCount, 0);
    ExpectEq(missingListing.fileCount, 0);
}

Test(FileCacheChainsBlocks)
{
    MemoryStack stack = mmStackReserve(Megabytes(1));
    FileCache fileCache = fcacheCreate(testPageSize());
    u32 fileCount = 1000;
    FileCacheFile* files = mmStackPush(&stack, fileCount * sizeof(FileCacheFile));
    u32* keys = mmStackPushAligned(&stack, fileCount * 8 * sizeof(u32), _Alignof(u32));
    Require(files && keys);
    for (u32 i = 0; i < fileCount; i += 1)
    {
        // NOTE: "d/f" and four digits.
        u32* key = keys + i * 8;
        key[0] = 'd';
        key[1] = '/';
        key[2] = 'f';
        key[3] = '0' + i / 1000 % 10;
        key[4] = '0' + i / 100 % 10;
        key[5] = '0' + i / 10 % 10;
        key[6] = '0' + i % 10;
        files[i].key.data = key;
        files[i].key.size = 7;
        files[i].size = i;
        files[i].modifiedTime = i * 2;
    }
    Require(fcacheAddDir(&fileCache, Str32Lit("d"), files, fileCount));
    Expect(fileCache.blockAllocator.blockCount > 1);

    FileCacheListing listing = fcacheListDir(&fileCache, &stack, Str32Lit("d"));
    Require(listing.fileCount == fileCount);
    ExpectEq(listing.childDirCount, 0);
    for (u32 i = 0; i < fileCount; i += 1)
    {
        Expect(str32Equals(listing.files[i].key, files[i].key));
        ExpectEq(listing.files[i].size, i);
        ExpectEq(listing.files[i].modifiedTime, i * 2);
    }
    sysFreePages(stack.memory);
}

Test(FileCacheReplacesDir)
{
    _Alignas(16) u8 buffer[4096];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    FileCache fileCache = fcacheCreate(testPageSize());
    FileCacheFile firstFiles[] =
    {
        {.key = Str32Lit("a/1"), .size = 1},
        {.key = Str32Lit("a/2"), .size = 2},
    };
    FileCacheFile secondFiles[] =
    {
        {.key = Str32Lit("a/3"), .size = 3},
    };
    Require(fcacheAddDir(&fileCache, Str32Lit("a"), firstFiles, ArrayCount(firstFiles)));
    Require(fcacheAddDir(&fileCache, Str32Lit("b"), 0, 0));
    Require(fcacheAddDir(&fileCache, Str32Lit("a"), secondFiles, ArrayCount(secondFiles)));

    FileCacheListing aListing = fcacheListDir(&fileCache, &stack, Str32Lit("a"));
    Require(aListing.fileCount == 1);
    Expect(str32Equals(aListing.files[0].key, Str32Lit("a/3")));
    ExpectEq(aListing.files[0].size, 3);

    // NOTE: The replaced directory keeps its place, and its old block is reused.
    FileCacheListing rootListing = fcacheListDir(&fileCache, &stack, Str32Lit(""));
    Require(rootListing.childDirCount == 2);
    Expect(str32Equals(rootListing.childDirNames[0], Str32Lit("a")));
    Expect(str32Equals(rootListing.childDirNames[1], Str32Lit("b")));
    uptr blockCount = fileCache.blockAllocator.blockCount;
    for (u32 i = 0; i < 10; i += 1)
    {
        Require(fcacheAddDir(&fileCache, Str32Lit("a"), firstFiles, ArrayCount(firstFiles)));
    }
    ExpectEq(fileCache.blockAllocator.blockCount, blockCount);
}

Test(FileCacheAddFailsCleanly)
{
    _Alignas(16) u8 buffer[4096];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    uptr pageSize = testPageSize();
    FileCache fileCache = fcacheCreate(pageSize);
    FileCacheFile oldFiles[] =
    {
        {.key = Str32Lit("a/old"), .size = 1},
    };
    Require(fcacheAddDir(&fileCache, Str32Lit("a"), oldFiles, ArrayCount(oldFiles)));

    // NOTE: A key as big as a whole block can't fit next to the directory path.
    MemoryStack keyStack = mmStackReserve(pageSize);
    FileCacheFile hugeFile = {0};
    hugeFile.key.size = pageSize / sizeof(u32);
    hugeFile.key.data = mmStackPushAligned(&keyStack, hugeFile.key.size * sizeof(u32), _Alignof(u32));
    Require(hugeFile.key.data);
    for (uptr i = 0; i < hugeFile.key.size; i += 1)
    {
        hugeFile.key.data[i] = 'k';
    }
    hugeFile.key.data[0] = 'a';
    hugeFile.key.data[1] = '/';
    Expect(!fcacheAddDir(&fileCache, Str32Lit("a"), &hugeFile, 1));
    sysFreePages(keyStack.memory);

    // NOTE: Replacing "a" with itself leaves one free block. A two-block chain takes it, then fails to reserve a
    // second page and hands the first back.
    Require(fcacheAddDir(&fileCache, Str32Lit("a"), oldFiles, ArrayCount(oldFiles)));
    Require(fileCache.blockAllocator.freeList);
    FileCacheFile manyFiles[200] = {0};
    for (u32 i = 0; i < ArrayCount(manyFiles); i += 1)
    {
        manyFiles[i].key = Str32Lit("a/some-file-name.txt");
    }
    uptr blockCount = fileCache.blockAllocator.blockCount;
    g_TestFailPageReserve = 1;
    Expect(!fcacheAddDir(&fileCache, Str32Lit("a"), manyFiles, ArrayCount(manyFiles)));
    g_TestFailPageReserve = 0;
    ExpectEq(fileCache.blockAllocator.blockCount, blockCount);
    Expect(fileCache.blockAllocator.freeList);

    FileCacheListing aListing = fcacheListDir(&fileCache, &stack, Str32Lit("a"));
    Require(aListing.fileCount == 1);
    Expect(str32Equals(aListing.files[0].key, Str32Lit("a/old")));
    FileCacheListing rootListing = fcacheListDir(&fileCache, &stack, Str32Lit(""));
    ExpectEq(rootListing.childDirCount, 1);
}

Test(FileCacheListStackFull)
{
    _Alignas(16) u8 buffer[16];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    FileCache fileCache = fcacheCreate(testPageSize());
    FileCacheFile files[] =
    {
        {.key = Str32Lit("a/1")},
        {.key = Str32Lit("a/2")},
    };
    Require(fcacheAddDir(&fileCache, Str32Lit("a"), files, ArrayCount(files)));
    FileCacheListing listing = fcacheListDir(&fileCache, &stack, Str32Lit("a"));
    ExpectEq(listing.fileCount, 0);
    ExpectEq(listing.childDirCount, 0);
}
