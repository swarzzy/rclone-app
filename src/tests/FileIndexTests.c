// File index tests (FileIndex.c).

static b32 testListingHasDir(FileIndexListing* listing, Str32 dir)
{
    for (u32 i = 0; i < listing->dirCount; i += 1)
    {
        if (str32Equals(listing->dirs[i], dir))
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
    FileIndex index = fiCreate(testPageSize());
    FileIndexFile files[] =
    {
        {.key = Str32Lit("b/a.txt"), .size = 5, .modified = 1700000000},
        {.key = Str32Lit("b/café.bin"), .size = 40, .modified = 1700000001},
    };
    Require(fiAddDir(&index, Str32Lit("b"), files, ArrayCount(files)));
    Require(fiAddDir(&index, Str32Lit("b/sub"), 0, 0));
    Require(fiAddDir(&index, Str32Lit("b/sub/deep"), 0, 0));
    Require(fiAddDir(&index, Str32Lit("bc"), 0, 0));
    // NOTE: One block per directory, even an empty one.
    ExpectEq(index.blocks.blockCount, 4);

    FileIndexListing root = fiListDir(&index, &stack, Str32Lit(""));
    ExpectEq(root.fileCount, 0);
    ExpectEq(root.dirCount, 2);
    Expect(testListingHasDir(&root, Str32Lit("b")));
    Expect(testListingHasDir(&root, Str32Lit("bc")));

    FileIndexListing b = fiListDir(&index, &stack, Str32Lit("b"));
    ExpectEq(b.dirCount, 1);
    Expect(testListingHasDir(&b, Str32Lit("b/sub")));
    Require(b.fileCount == 2);
    Expect(str32Equals(b.files[0].key, Str32Lit("b/a.txt")));
    ExpectEq(b.files[0].size, 5);
    ExpectEq(b.files[0].modified, 1700000000);
    Expect(str32Equals(b.files[1].key, Str32Lit("b/café.bin")));
    ExpectEq(b.files[1].size, 40);
    ExpectEq(b.files[1].modified, 1700000001);

    FileIndexListing sub = fiListDir(&index, &stack, Str32Lit("b/sub"));
    ExpectEq(sub.fileCount, 0);
    ExpectEq(sub.dirCount, 1);
    Expect(testListingHasDir(&sub, Str32Lit("b/sub/deep")));

    FileIndexListing missing = fiListDir(&index, &stack, Str32Lit("nope"));
    ExpectEq(missing.dirCount, 0);
    ExpectEq(missing.fileCount, 0);
}

Test(FileIndexChainsBlocks)
{
    MemoryStack stack = mmStackReserve(Megabytes(1));
    FileIndex index = fiCreate(testPageSize());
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
        files[i].modified = i * 2;
    }
    Require(fiAddDir(&index, Str32Lit("d"), files, fileCount));
    Expect(index.blocks.blockCount > 1);

    FileIndexListing listing = fiListDir(&index, &stack, Str32Lit("d"));
    Require(listing.fileCount == fileCount);
    ExpectEq(listing.dirCount, 0);
    for (u32 i = 0; i < fileCount; i += 1)
    {
        Expect(str32Equals(listing.files[i].key, files[i].key));
        ExpectEq(listing.files[i].size, i);
        ExpectEq(listing.files[i].modified, i * 2);
    }
    sysFreePages(stack.memory);
}

Test(FileIndexReplacesDir)
{
    _Alignas(16) u8 buffer[4096];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    FileIndex index = fiCreate(testPageSize());
    FileIndexFile first[] =
    {
        {.key = Str32Lit("a/1"), .size = 1},
        {.key = Str32Lit("a/2"), .size = 2},
    };
    FileIndexFile second[] =
    {
        {.key = Str32Lit("a/3"), .size = 3},
    };
    Require(fiAddDir(&index, Str32Lit("a"), first, ArrayCount(first)));
    Require(fiAddDir(&index, Str32Lit("b"), 0, 0));
    Require(fiAddDir(&index, Str32Lit("a"), second, ArrayCount(second)));

    FileIndexListing a = fiListDir(&index, &stack, Str32Lit("a"));
    Require(a.fileCount == 1);
    Expect(str32Equals(a.files[0].key, Str32Lit("a/3")));
    ExpectEq(a.files[0].size, 3);

    // NOTE: The replaced directory keeps its place, and its old block is reused.
    FileIndexListing root = fiListDir(&index, &stack, Str32Lit(""));
    Require(root.dirCount == 2);
    Expect(str32Equals(root.dirs[0], Str32Lit("a")));
    Expect(str32Equals(root.dirs[1], Str32Lit("b")));
    uptr blockCount = index.blocks.blockCount;
    for (u32 i = 0; i < 10; i += 1)
    {
        Require(fiAddDir(&index, Str32Lit("a"), first, ArrayCount(first)));
    }
    ExpectEq(index.blocks.blockCount, blockCount);
}

Test(FileIndexAddFailsCleanly)
{
    _Alignas(16) u8 buffer[4096];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    uptr pageSize = testPageSize();
    FileIndex index = fiCreate(pageSize);
    FileIndexFile old[] =
    {
        {.key = Str32Lit("a/old"), .size = 1},
    };
    Require(fiAddDir(&index, Str32Lit("a"), old, ArrayCount(old)));

    // NOTE: A key as big as a whole block can't fit next to the directory path.
    MemoryStack keyStack = mmStackReserve(pageSize);
    FileIndexFile huge = {0};
    huge.key.size = pageSize / sizeof(u32);
    huge.key.data = mmStackPushAligned(&keyStack, huge.key.size * sizeof(u32), _Alignof(u32));
    Require(huge.key.data);
    for (uptr i = 0; i < huge.key.size; i += 1)
    {
        huge.key.data[i] = 'k';
    }
    huge.key.data[0] = 'a';
    huge.key.data[1] = '/';
    Expect(!fiAddDir(&index, Str32Lit("a"), &huge, 1));
    sysFreePages(keyStack.memory);

    // NOTE: Replacing "a" with itself leaves one free block. A two-block chain takes it, then fails to reserve a
    // second page and hands the first back.
    Require(fiAddDir(&index, Str32Lit("a"), old, ArrayCount(old)));
    Require(index.blocks.freeList);
    FileIndexFile many[200] = {0};
    for (u32 i = 0; i < ArrayCount(many); i += 1)
    {
        many[i].key = Str32Lit("a/some-file-name.txt");
    }
    uptr blockCount = index.blocks.blockCount;
    g_TestFailPageReserve = 1;
    Expect(!fiAddDir(&index, Str32Lit("a"), many, ArrayCount(many)));
    g_TestFailPageReserve = 0;
    ExpectEq(index.blocks.blockCount, blockCount);
    Expect(index.blocks.freeList);

    FileIndexListing a = fiListDir(&index, &stack, Str32Lit("a"));
    Require(a.fileCount == 1);
    Expect(str32Equals(a.files[0].key, Str32Lit("a/old")));
    FileIndexListing root = fiListDir(&index, &stack, Str32Lit(""));
    ExpectEq(root.dirCount, 1);
}

Test(FileIndexListStackFull)
{
    _Alignas(16) u8 buffer[16];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    FileIndex index = fiCreate(testPageSize());
    FileIndexFile files[] =
    {
        {.key = Str32Lit("a/1")},
        {.key = Str32Lit("a/2")},
    };
    Require(fiAddDir(&index, Str32Lit("a"), files, ArrayCount(files)));
    FileIndexListing listing = fiListDir(&index, &stack, Str32Lit("a"));
    ExpectEq(listing.fileCount, 0);
    ExpectEq(listing.dirCount, 0);
}
