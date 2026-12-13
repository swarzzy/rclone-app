// File cache tests. testCheckNames is in RcloneTests.c.

static void testFreeCache(FileCache* cache)
{
    sysFreePages(cache->dirs.memory);
    sysFreePages(cache->blocks.memory);
    sysFreePages(cache->hot.memory);
}

// NOTE: An ASCII name on stack.
static Str32 testMakeName(MemoryStack* stack, const char* format, u32 n)
{
    char text[32];
    i32 length = stbsp_snprintf(text, sizeof(text), format, n);
    Str32 name =
    {
        .data = mmStackPushAligned(stack, (uptr)length * sizeof(u32), _Alignof(u32)),
        .size = (uptr)length,
    };
    for (i32 i = 0; i < length; i += 1)
    {
        name.data[i] = (u8)text[i];
    }
    return name;
}

Test(FileCacheStoreAndOpen)
{
    FileCache cache = {0};
    Require(fcCreate(&cache));
    fcOpen(&cache, Str32Lit("bucket/dir"));
    Expect(!cache.openCached);
    ExpectEq(cache.fileCount, 0);
    Expect(str32Equals(cache.openPath, Str32Lit("bucket/dir")));

    RcloneFile files[] =
    {
        {
            .name = Str32Lit("sub"),
            .isDir = 1,
        },
        {
            .name = Str32Lit("b.txt"),
            .size = 5,
        },
        {
            .name = Str32Lit("A.txt"),
            .size = 300,
        },
    };
    fcStore(&cache, Str32Lit("bucket/dir"), files, ArrayCount(files));
    Expect(cache.openCached);
    Require(cache.fileCount == 3);
    Expect(testCheckNames(cache.files, "sub A.txt b.txt"));
    ExpectEq(cache.files[1].size, 300);
    Expect(cache.files[0].isDir);

    fcSort(&cache, RcloneSort_SizeAscending);
    Expect(testCheckNames(cache.files, "sub b.txt A.txt"));

    // NOTE: Another directory doesn't touch the open one; opening it later keeps the sort.
    fcStore(&cache, Str32Lit("bucket"), files, 1);
    ExpectEq(cache.fileCount, 3);
    fcOpen(&cache, Str32Lit("bucket"));
    Expect(cache.openCached);
    ExpectEq(cache.fileCount, 1);
    fcOpen(&cache, Str32Lit("bucket/dir"));
    Expect(testCheckNames(cache.files, "sub b.txt A.txt"));

    // NOTE: A refresh replaces the listing, and its blocks are reused.
    uptr blocksUsed = cache.blocks.used;
    fcStore(&cache, Str32Lit("bucket/dir"), files + 1, 1);
    Require(cache.fileCount == 1);
    Expect(testCheckNames(cache.files, "b.txt"));
    ExpectEq(cache.blocks.used, blocksUsed);

    // NOTE: An empty listing is cached too.
    fcStore(&cache, Str32Lit("bucket/dir"), files, 0);
    Expect(cache.openCached);
    ExpectEq(cache.fileCount, 0);
    testFreeCache(&cache);
}

Test(FileCacheManyDirsAndFiles)
{
    MemoryStack stack = mmStackReserve(Megabytes(64));
    FileCache cache = {0};
    Require(fcCreate(&cache) && stack.memory);

    // NOTE: 2000 directories, each with one file named after it: every lookup goes through the trie.
    for (u32 i = 0; i < 2000; i += 1)
    {
        RcloneFile file =
        {
            .name = testMakeName(&stack, "f%u", i),
        };
        fcStore(&cache, testMakeName(&stack, "d%u", i), &file, 1);
    }
    for (u32 i = 0; i < 2000; i += 1)
    {
        fcOpen(&cache, testMakeName(&stack, "d%u", i));
        if (!Expect(cache.fileCount == 1))
        {
            break;
        }
        Expect(str32Equals(cache.files[0].name, testMakeName(&stack, "f%u", i)));
    }

    // NOTE: 12000 files span many blocks.
    u32 count = 12000;
    RcloneFile* files = mmStackPushAligned(&stack, count * sizeof(RcloneFile), _Alignof(RcloneFile));
    Require(files);
    for (u32 i = 0; i < count; i += 1)
    {
        RcloneFile file =
        {
            .name = testMakeName(&stack, "file%u.txt", count - i),
            .size = i,
        };
        files[i] = file;
    }
    fcOpen(&cache, Str32Lit("big"));
    fcStore(&cache, Str32Lit("big"), files, count);
    Require(cache.fileCount == count);
    Expect(str32Equals(cache.files[0].name, Str32Lit("file1.txt")));
    Expect(str32Equals(cache.files[count - 1].name, Str32Lit("file9999.txt")));
    fcSort(&cache, RcloneSort_SizeDescending);
    ExpectEq(cache.files[0].size, count - 1);
    Expect(str32Equals(cache.files[0].name, Str32Lit("file1.txt")));

    testFreeCache(&cache);
    sysFreePages(stack.memory);
}
