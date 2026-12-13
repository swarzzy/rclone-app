// File index tests (FileIndex.c).

static b32 testDoesListingHaveChildDir(FileIndexListing* listing, Str32 dirName)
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

Test(FileIndexAddAndList)
{
    _Alignas(16) u8 buffer[4096];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    FileIndex fileIndex = fiCreateIndex(testPageSize());
    FileIndexFile files[] =
    {
        {.key = Str32Lit("b/a.txt"), .size = 5, .modifiedTime = 1700000000},
        {.key = Str32Lit("b/café.bin"), .size = 40, .modifiedTime = 1700000001},
    };
    Require(fiAddDir(&fileIndex, Str32Lit("b"), files, ArrayCount(files)));
    Require(fiAddDir(&fileIndex, Str32Lit("b/sub"), 0, 0));
    Require(fiAddDir(&fileIndex, Str32Lit("b/sub/deep"), 0, 0));
    Require(fiAddDir(&fileIndex, Str32Lit("bc"), 0, 0));
    // NOTE: One block per directory, even an empty one.
    ExpectEq(fileIndex.blockAllocator.blockCount, 4);

    FileIndexListing rootListing = fiListDir(&fileIndex, &stack, Str32Lit(""));
    ExpectEq(rootListing.fileCount, 0);
    ExpectEq(rootListing.childDirCount, 2);
    Expect(testDoesListingHaveChildDir(&rootListing, Str32Lit("b")));
    Expect(testDoesListingHaveChildDir(&rootListing, Str32Lit("bc")));

    FileIndexListing bListing = fiListDir(&fileIndex, &stack, Str32Lit("b"));
    ExpectEq(bListing.childDirCount, 1);
    Expect(testDoesListingHaveChildDir(&bListing, Str32Lit("b/sub")));
    Require(bListing.fileCount == 2);
    Expect(str32Equals(bListing.files[0].key, Str32Lit("b/a.txt")));
    ExpectEq(bListing.files[0].size, 5);
    ExpectEq(bListing.files[0].modifiedTime, 1700000000);
    Expect(str32Equals(bListing.files[1].key, Str32Lit("b/café.bin")));
    ExpectEq(bListing.files[1].size, 40);
    ExpectEq(bListing.files[1].modifiedTime, 1700000001);

    FileIndexListing subListing = fiListDir(&fileIndex, &stack, Str32Lit("b/sub"));
    ExpectEq(subListing.fileCount, 0);
    ExpectEq(subListing.childDirCount, 1);
    Expect(testDoesListingHaveChildDir(&subListing, Str32Lit("b/sub/deep")));

    FileIndexListing missingListing = fiListDir(&fileIndex, &stack, Str32Lit("nope"));
    ExpectEq(missingListing.childDirCount, 0);
    ExpectEq(missingListing.fileCount, 0);
}

Test(FileIndexChainsBlocks)
{
    MemoryStack stack = mmStackReserve(Megabytes(1));
    FileIndex fileIndex = fiCreateIndex(testPageSize());
    u32 fileCount = 1000;
    FileIndexFile* files = mmStackPush(&stack, fileCount * sizeof(FileIndexFile));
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
    Require(fiAddDir(&fileIndex, Str32Lit("d"), files, fileCount));
    Expect(fileIndex.blockAllocator.blockCount > 1);

    FileIndexListing listing = fiListDir(&fileIndex, &stack, Str32Lit("d"));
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

Test(FileIndexReplacesDir)
{
    _Alignas(16) u8 buffer[4096];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    FileIndex fileIndex = fiCreateIndex(testPageSize());
    FileIndexFile firstFiles[] =
    {
        {.key = Str32Lit("a/1"), .size = 1},
        {.key = Str32Lit("a/2"), .size = 2},
    };
    FileIndexFile secondFiles[] =
    {
        {.key = Str32Lit("a/3"), .size = 3},
    };
    Require(fiAddDir(&fileIndex, Str32Lit("a"), firstFiles, ArrayCount(firstFiles)));
    Require(fiAddDir(&fileIndex, Str32Lit("b"), 0, 0));
    Require(fiAddDir(&fileIndex, Str32Lit("a"), secondFiles, ArrayCount(secondFiles)));

    FileIndexListing aListing = fiListDir(&fileIndex, &stack, Str32Lit("a"));
    Require(aListing.fileCount == 1);
    Expect(str32Equals(aListing.files[0].key, Str32Lit("a/3")));
    ExpectEq(aListing.files[0].size, 3);

    // NOTE: The replaced directory keeps its place, and its old block is reused.
    FileIndexListing rootListing = fiListDir(&fileIndex, &stack, Str32Lit(""));
    Require(rootListing.childDirCount == 2);
    Expect(str32Equals(rootListing.childDirNames[0], Str32Lit("a")));
    Expect(str32Equals(rootListing.childDirNames[1], Str32Lit("b")));
    uptr blockCount = fileIndex.blockAllocator.blockCount;
    for (u32 i = 0; i < 10; i += 1)
    {
        Require(fiAddDir(&fileIndex, Str32Lit("a"), firstFiles, ArrayCount(firstFiles)));
    }
    ExpectEq(fileIndex.blockAllocator.blockCount, blockCount);
}

Test(FileIndexAddFailsCleanly)
{
    _Alignas(16) u8 buffer[4096];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    uptr pageSize = testPageSize();
    FileIndex fileIndex = fiCreateIndex(pageSize);
    FileIndexFile oldFiles[] =
    {
        {.key = Str32Lit("a/old"), .size = 1},
    };
    Require(fiAddDir(&fileIndex, Str32Lit("a"), oldFiles, ArrayCount(oldFiles)));

    // NOTE: A key as big as a whole block can't fit next to the directory path.
    MemoryStack keyStack = mmStackReserve(pageSize);
    FileIndexFile hugeFile = {0};
    hugeFile.key.size = pageSize / sizeof(u32);
    hugeFile.key.data = mmStackPushAligned(&keyStack, hugeFile.key.size * sizeof(u32), _Alignof(u32));
    Require(hugeFile.key.data);
    for (uptr i = 0; i < hugeFile.key.size; i += 1)
    {
        hugeFile.key.data[i] = 'k';
    }
    hugeFile.key.data[0] = 'a';
    hugeFile.key.data[1] = '/';
    Expect(!fiAddDir(&fileIndex, Str32Lit("a"), &hugeFile, 1));
    sysFreePages(keyStack.memory);

    // NOTE: Replacing "a" with itself leaves one free block. A two-block chain takes it, then fails to reserve a
    // second page and hands the first back.
    Require(fiAddDir(&fileIndex, Str32Lit("a"), oldFiles, ArrayCount(oldFiles)));
    Require(fileIndex.blockAllocator.freeList);
    FileIndexFile manyFiles[200] = {0};
    for (u32 i = 0; i < ArrayCount(manyFiles); i += 1)
    {
        manyFiles[i].key = Str32Lit("a/some-file-name.txt");
    }
    uptr blockCount = fileIndex.blockAllocator.blockCount;
    g_TestFailPageReserve = 1;
    Expect(!fiAddDir(&fileIndex, Str32Lit("a"), manyFiles, ArrayCount(manyFiles)));
    g_TestFailPageReserve = 0;
    ExpectEq(fileIndex.blockAllocator.blockCount, blockCount);
    Expect(fileIndex.blockAllocator.freeList);

    FileIndexListing aListing = fiListDir(&fileIndex, &stack, Str32Lit("a"));
    Require(aListing.fileCount == 1);
    Expect(str32Equals(aListing.files[0].key, Str32Lit("a/old")));
    FileIndexListing rootListing = fiListDir(&fileIndex, &stack, Str32Lit(""));
    ExpectEq(rootListing.childDirCount, 1);
}

Test(FileIndexListStackFull)
{
    _Alignas(16) u8 buffer[16];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    FileIndex fileIndex = fiCreateIndex(testPageSize());
    FileIndexFile files[] =
    {
        {.key = Str32Lit("a/1")},
        {.key = Str32Lit("a/2")},
    };
    Require(fiAddDir(&fileIndex, Str32Lit("a"), files, ArrayCount(files)));
    FileIndexListing listing = fiListDir(&fileIndex, &stack, Str32Lit("a"));
    ExpectEq(listing.fileCount, 0);
    ExpectEq(listing.childDirCount, 0);
}
