// Memory allocator tests, over caller buffers and reserved pages.

Test(MemoryPushAlignment)
{
    _Alignas(64) u8 buffer[1024];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));

    u8* a = mmStackPushAligned(&stack, 1, 1);
    u8* b = mmStackPush(&stack, 3);
    u8* c = mmStackPushAligned(&stack, 8, 64);
    u8* d = mmStackPushAligned(&stack, 1, 1);
    Require(a && b && c && d);

    Expect(a == buffer);
    ExpectEq(b - buffer, MM_DEFAULT_ALIGNMENT);
    ExpectEq(c - buffer, 64);
    ExpectEq(d - buffer, 72);
    ExpectEq(stack.used, 73);
}

Test(MemoryZeroStackIsEmpty)
{
    MemoryStack stack = {0};
    Expect(mmStackPush(&stack, 1) == 0);
    ExpectEq(mmStackGetMark(&stack).used, 0);

    // NOTE: A failed page allocation gives the same empty stack.
    MemoryStack failed = mmStackCreate(0, Megabytes(1));
    ExpectEq(failed.size, 0);
    Expect(mmStackPush(&failed, 1) == 0);
}

Test(MemoryFillsExactly)
{
    _Alignas(16) u8 buffer[64];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));

    Expect(mmStackPush(&stack, 48) == buffer);
    // NOTE: 16 bytes left: a 16-byte push fits exactly, one more byte does not.
    Expect(mmStackPush(&stack, 17) == 0);
    ExpectEq(stack.used, 48);
    Expect(mmStackPush(&stack, 16) == buffer + 48);
    ExpectEq(stack.used, 64);
    Expect(mmStackPushAligned(&stack, 1, 1) == 0);
}

Test(MemoryPaddingDoesNotFit)
{
    _Alignas(128) u8 buffer[80];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));

    mmStackPushAligned(&stack, 1, 1);
    // NOTE: 79 bytes left, but aligning to 128 needs 127 bytes of padding.
    Expect(mmStackPushAligned(&stack, 1, 128) == 0);
    ExpectEq(stack.used, 1);
}

Test(MemoryRewind)
{
    _Alignas(16) u8 buffer[256];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));

    mmStackPushAligned(&stack, 10, 1);
    MemoryStackMark mark = mmStackGetMark(&stack);
    mmStackPush(&stack, 100);
    mmStackPush(&stack, 50);

    mmStackRewind(&stack, mark);
    ExpectEq(stack.used, 10);
    // NOTE: The next push lands right after the memory still in use.
    Expect(mmStackPushAligned(&stack, 1, 1) == buffer + 10);
}

Test(MemoryNestedMarks)
{
    _Alignas(16) u8 buffer[256];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));

    MemoryStackMark outer = mmStackGetMark(&stack);
    mmStackPush(&stack, 32);
    MemoryStackMark inner = mmStackGetMark(&stack);
    mmStackPush(&stack, 64);

    mmStackRewind(&stack, inner);
    ExpectEq(stack.used, 32);
    mmStackRewind(&stack, outer);
    ExpectEq(stack.used, 0);
}

Test(MemoryHugePushFails)
{
    _Alignas(16) u8 buffer[64];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    mmStackPush(&stack, 8);

    // NOTE: Sizes that would wrap the address math must fail, not return memory past the end.
    Expect(mmStackPush(&stack, (uptr)-1) == 0);
    Expect(mmStackPush(&stack, (uptr)-1 - 8) == 0);
    Expect(mmStackPushAligned(&stack, (uptr)0 - (uptr)buffer, 1) == 0);
    ExpectEq(stack.used, 8);
}

Test(MemoryUnalignedBase)
{
    _Alignas(64) u8 raw[256];
    MemoryStack stack = mmStackCreate(raw + 1, sizeof(raw) - 1);

    // NOTE: Alignment is of the address, not of the offset into the block.
    u8* a = mmStackPush(&stack, 4);
    Require(a);
    Expect(a == raw + 16);
    ExpectEq(stack.used, 15 + 4);

    u8* b = mmStackPushAligned(&stack, 1, 64);
    Expect(b == raw + 64);
}

// NOTE: Asks the OS, so a commit the stack only thinks it made shows up.
static b32 testIsCommitted(void* address)
{
    MEMORY_BASIC_INFORMATION info = {0};
    VirtualQuery(address, &info, sizeof(info));
    return info.State == MEM_COMMIT;
}

Test(MemoryReserveCommitsOnPush)
{
    MemoryStack stack = mmStackReserve(Megabytes(1));
    Require(stack.memory);
    ExpectEq(stack.committed, 0);
    Expect(!testIsCommitted(stack.memory));

    u8* a = mmStackPush(&stack, 1);
    Require(a);
    a[0] = 1;
    ExpectEq(stack.committed, MM_COMMIT_STEP);
    Expect(testIsCommitted(stack.memory + MM_COMMIT_STEP - 1));
    Expect(!testIsCommitted(stack.memory + MM_COMMIT_STEP));

    // NOTE: A push across the committed end commits up to the next step past it.
    u8* b = mmStackPush(&stack, MM_COMMIT_STEP);
    Require(b);
    b[MM_COMMIT_STEP - 1] = 1;
    ExpectEq(stack.committed, 2 * MM_COMMIT_STEP);
    Expect(!testIsCommitted(stack.memory + 2 * MM_COMMIT_STEP));

    // NOTE: Rewind keeps the pages, and the whole reserve is usable, nothing past it.
    mmStackRewind(&stack, (MemoryStackMark){0});
    ExpectEq(stack.committed, 2 * MM_COMMIT_STEP);
    u8* all = mmStackPush(&stack, Megabytes(1));
    Require(all);
    all[Megabytes(1) - 1] = 1;
    ExpectEq(stack.committed, Megabytes(1));
    Expect(mmStackPush(&stack, 1) == 0);

    sysFreePages(stack.memory);
}

Test(MemoryReserveOddSize)
{
    // NOTE: The last commit stops at the reserve's end, which need not be a whole step.
    uptr size = MM_COMMIT_STEP + 100;
    MemoryStack stack = mmStackReserve(size);
    Require(stack.memory);
    u8* a = mmStackPush(&stack, size);
    Require(a);
    a[size - 1] = 1;
    ExpectEq(stack.committed, size);
    Expect(mmStackPush(&stack, 1) == 0);
    sysFreePages(stack.memory);
}

Test(MemoryReserveFails)
{
    // NOTE: A failed reserve gives the empty stack.
    MemoryStack failed = mmStackReserve((uptr)1 << 62);
    Expect(failed.memory == 0);
    Expect(mmStackPush(&failed, 1) == 0);
}

Test(MemoryBlockZeroIsEmpty)
{
    u8* result = 0;
    MemoryBlock blocks = {0};
    Expect(!mmBlockAlloc(&blocks, &result));
}

Test(MemoryBlockBufferFillsExactly)
{
    u8* result = 0;
    uptr pageSize = sysGetPageSize();
    u8* buffer = sysReservePages(3 * pageSize);
    Require(buffer);
    if (!Expect(sysCommitPages(buffer, 3 * pageSize)))
    {
        sysFreePages(buffer);
        return;
    }
    MemoryBlock blocks = {0};
    Require(mmBlockCreate(buffer, 3 * pageSize, &blocks));

    for (uptr i = 0; i < 3; i += 1)
    {
        u8* block = 0;
        Require(mmBlockAlloc(&blocks, &block));
        Expect(block == buffer + i * pageSize);
        ExpectEq((uptr)block % pageSize, 0);
        memset(block, (i32)i + 1, pageSize);
    }
    Expect(!mmBlockAlloc(&blocks, &result));
    Expect(!mmBlockAlloc(&blocks, &result));
    for (uptr i = 0; i < 3 * pageSize; i += 1)
    {
        ExpectEq(buffer[i], i / pageSize + 1);
    }
    sysFreePages(buffer);
}

Test(MemoryBlockUnalignedBuffer)
{
    u8* result = 0;
    uptr pageSize = sysGetPageSize();
    u8* buffer = sysReservePages(3 * pageSize);
    Require(buffer);
    if (!Expect(sysCommitPages(buffer, 3 * pageSize)))
    {
        sysFreePages(buffer);
        return;
    }
    MemoryBlock partial = {0};
    Expect(!mmBlockCreate(buffer + 1, pageSize - 2, &partial));
    Expect(!mmBlockAlloc(&partial, &result));
    MemoryBlock shortPage = {0};
    Expect(!mmBlockCreate(buffer + 1, 2 * pageSize - 2, &shortPage));
    Expect(!mmBlockAlloc(&shortPage, &result));
    MemoryBlock exact = {0};
    Require(mmBlockCreate(buffer + 1, 2 * pageSize - 1, &exact));
    Expect(mmBlockAlloc(&exact, &result) && result == buffer + pageSize);
    Expect(!mmBlockAlloc(&exact, &result));
    MemoryBlock odd = {0};
    Require(mmBlockCreate(buffer + 1, 2 * pageSize, &odd));
    Expect(mmBlockAlloc(&odd, &result) && result == buffer + pageSize);
    Expect(!mmBlockAlloc(&odd, &result));
    MemoryBlock noBuffer = {0};
    Expect(!mmBlockCreate(0, pageSize, &noBuffer));
    Expect(!mmBlockAlloc(&noBuffer, &result));
    MemoryBlock zeroSize = {0};
    Expect(!mmBlockCreate(buffer, 0, &zeroSize));
    Expect(!mmBlockAlloc(&zeroSize, &result));
    sysFreePages(buffer);
}

Test(MemoryBlockReuseOrder)
{
    u8* result = 0;
    uptr pageSize = sysGetPageSize();
    MemoryBlock blocks = {0};
    Require(mmBlockReserve(3 * pageSize, &blocks));
    u8* a = 0;
    Require(mmBlockAlloc(&blocks, &a));
    u8* b = 0;
    Require(mmBlockAlloc(&blocks, &b));
    b[pageSize - 1] = 42;

    mmBlockFree(&blocks, a);
    Expect(mmBlockAlloc(&blocks, &result) && result == a);
    Expect(!testIsCommitted(blocks.memory + 2 * pageSize));

    u8* c = 0;
    Require(mmBlockAlloc(&blocks, &c));
    Expect(!mmBlockAlloc(&blocks, &result));
    for (i32 i = 0; i < 2; i += 1)
    {
        mmBlockFree(&blocks, a);
        mmBlockFree(&blocks, c);
        Expect(mmBlockAlloc(&blocks, &result) && result == c);
        Expect(mmBlockAlloc(&blocks, &result) && result == a);
        Expect(!mmBlockAlloc(&blocks, &result));
        ExpectEq(b[pageSize - 1], 42);
    }
    sysFreePages(blocks.memory);
}

Test(MemoryBlockReserveCommitsOnAlloc)
{
    u8* result = 0;
    uptr pageSize = sysGetPageSize();
    MemoryBlock blocks = {0};
    Require(mmBlockReserve(3 * pageSize, &blocks));
    for (uptr i = 0; i < 3; i += 1)
    {
        u8* page = blocks.memory + i * pageSize;
        Expect(!testIsCommitted(page));
        u8* block = 0;
        Require(mmBlockAlloc(&blocks, &block));
        Require(block == page);
        ExpectEq((uptr)block % pageSize, 0);
        Expect(testIsCommitted(block));
        block[pageSize - 1] = 1;
    }
    Expect(!mmBlockAlloc(&blocks, &result));
    mmBlockFree(&blocks, blocks.memory);
    Expect(testIsCommitted(blocks.memory));
    Expect(mmBlockAlloc(&blocks, &result) && result == blocks.memory);
    sysFreePages(blocks.memory);
}

Test(MemoryBlockReserveOddSize)
{
    u8* result = 0;
    uptr pageSize = sysGetPageSize();
    MemoryBlock zero = {0};
    Expect(!mmBlockReserve(0, &zero));
    Expect(!zero.memory);
    Expect(!mmBlockAlloc(&zero, &result));
    MemoryBlock tooSmall = {0};
    Expect(!mmBlockReserve(pageSize - 1, &tooSmall));
    Expect(!tooSmall.memory);
    Expect(!mmBlockAlloc(&tooSmall, &result));

    MemoryBlock blocks = {0};
    Require(mmBlockReserve(2 * pageSize - 1, &blocks));
    Expect(mmBlockAlloc(&blocks, &result) && result == blocks.memory);
    Expect(!mmBlockAlloc(&blocks, &result));
    sysFreePages(blocks.memory);
}

Test(MemoryBlockReserveFails)
{
    u8* result = 0;
    MemoryBlock failed = {0};
    Expect(!mmBlockReserve((uptr)1 << 62, &failed));
    Expect(!failed.memory);
    Expect(!mmBlockAlloc(&failed, &result));
}

Test(MemoryBlockCommitFails)
{
    u8* result = 0;
    uptr pageSize = sysGetPageSize();
    MemoryBlock blocks = {0};
    Require(mmBlockReserve(2 * pageSize, &blocks));
    u8* a = 0;
    Require(mmBlockAlloc(&blocks, &a));
    g_TestFailPageCommit = 1;
    Expect(!mmBlockAlloc(&blocks, &result));
    Expect(!testIsCommitted(blocks.memory + pageSize));
    mmBlockFree(&blocks, a);
    Expect(mmBlockAlloc(&blocks, &result) && result == a);
    g_TestFailPageCommit = 0;
    Expect(mmBlockAlloc(&blocks, &result) && result == blocks.memory + pageSize);
    Expect(!mmBlockAlloc(&blocks, &result));
    sysFreePages(blocks.memory);
}
