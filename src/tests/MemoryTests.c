// MemoryStack tests. Each test frees its stack, so g_TestPlatform.liveBlocks starts at 0.

Test(MemoryPushAlignment)
{
    MemoryStack stack = {0};
    u8* a = mmStackPushAligned(&stack, 1, 1);
    u8* b = mmStackPush(&stack, 3);
    u8* c = mmStackPushAligned(&stack, 8, 64);
    u8* d = mmStackPushAligned(&stack, 1, 1);
    Require(a && b && c && d);

    ExpectEq((uptr)b % MM_DEFAULT_ALIGNMENT, 0);
    ExpectEq((uptr)c % 64, 0);
    Expect(b > a && c >= b + 3 && d >= c + 8);
    ExpectEq(g_TestPlatform.liveBlocks, 1);

    mmStackFree(&stack);
}

Test(MemoryZeroStackIsEmpty)
{
    MemoryStack stack = {0};
    MemoryStackMark mark = mmStackGetMark(&stack);
    Expect(mark.block == 0);
    ExpectEq(mark.used, 0);

    // NOTE: Rewinding and freeing an empty stack does nothing.
    mmStackRewind(&stack, mark);
    mmStackFree(&stack);
    Expect(stack.block == 0);
    ExpectEq(g_TestPlatform.liveBlocks, 0);
}

Test(MemoryGrowsNewBlock)
{
    MemoryStack stack = {0};
    stack.blockSize = Kilobytes(64);

    u8* a = mmStackPush(&stack, Kilobytes(40));
    u8* b = mmStackPush(&stack, Kilobytes(40));
    Require(a && b);
    ExpectEq(g_TestPlatform.liveBlocks, 2);
    Expect(stack.block->prev != 0);

    // NOTE: The two pushes are in different blocks and must not overlap.
    Expect(b + Kilobytes(40) <= a || a + Kilobytes(40) <= b);
    a[Kilobytes(40) - 1] = 1;
    b[0] = 2;
    ExpectEq(a[Kilobytes(40) - 1], 1);

    mmStackFree(&stack);
    ExpectEq(g_TestPlatform.liveBlocks, 0);
}

Test(MemoryBigPushOwnBlock)
{
    MemoryStack stack = {0};
    stack.blockSize = Kilobytes(64);

    u8* big = mmStackPushAligned(&stack, Megabytes(3), 4096);
    Require(big);
    ExpectEq((uptr)big % 4096, 0);
    Expect(stack.block->size >= Megabytes(3));
    big[Megabytes(3) - 1] = 7;

    mmStackFree(&stack);
}

Test(MemoryRewindFreesBlocks)
{
    MemoryStack stack = {0};
    stack.blockSize = Kilobytes(64);

    u8* first = mmStackPush(&stack, 100);
    MemoryStackMark mark = mmStackGetMark(&stack);
    for (u32 i = 0; i < 4; i += 1)
    {
        mmStackPush(&stack, Kilobytes(40));
    }
    ExpectEq(g_TestPlatform.liveBlocks, 4);

    mmStackRewind(&stack, mark);
    ExpectEq(g_TestPlatform.liveBlocks, 1);
    Expect(stack.block == mark.block);
    ExpectEq(stack.block->used, mark.used);

    // NOTE: The next push lands right after the memory still in use.
    u8* next = mmStackPushAligned(&stack, 1, 1);
    Expect(next == first + 100);

    mmStackFree(&stack);
}

Test(MemoryRewindToZeroKeepsOldest)
{
    MemoryStack stack = {0};
    stack.blockSize = Kilobytes(64);
    MemoryStackMark empty = mmStackGetMark(&stack);

    u8* a = mmStackPush(&stack, Kilobytes(40));
    mmStackPush(&stack, Kilobytes(40));
    ExpectEq(g_TestPlatform.liveBlocks, 2);

    // NOTE: A scratch stack rewound every frame keeps one block instead of going back to the OS.
    mmStackRewind(&stack, empty);
    ExpectEq(g_TestPlatform.liveBlocks, 1);
    ExpectEq(stack.block->used, 0);
    Expect(mmStackPush(&stack, 16) == a);

    mmStackFree(&stack);
}

Test(MemoryNestedMarks)
{
    MemoryStack stack = {0};
    stack.blockSize = Kilobytes(64);

    MemoryStackMark outer = mmStackGetMark(&stack);
    mmStackPush(&stack, 1000);
    MemoryStackMark inner = mmStackGetMark(&stack);
    mmStackPush(&stack, Kilobytes(63));
    ExpectEq(g_TestPlatform.liveBlocks, 2);

    mmStackRewind(&stack, inner);
    ExpectEq(g_TestPlatform.liveBlocks, 1);
    ExpectEq(stack.block->used, inner.used);

    mmStackRewind(&stack, outer);
    ExpectEq(stack.block->used, 0);

    mmStackFree(&stack);
}

Test(MemoryRewindToMiddleBlock)
{
    MemoryStack stack = {0};
    stack.blockSize = Kilobytes(64);

    mmStackPush(&stack, Kilobytes(40));
    u8* middle = mmStackPush(&stack, Kilobytes(40));
    MemoryStackMark mark = mmStackGetMark(&stack);
    mmStackPush(&stack, Kilobytes(40));
    mmStackPush(&stack, Kilobytes(40));
    ExpectEq(g_TestPlatform.liveBlocks, 4);

    mmStackRewind(&stack, mark);
    ExpectEq(g_TestPlatform.liveBlocks, 2);
    Expect(stack.block == mark.block);

    // NOTE: A push that still fits goes right after the middle block's data, aligned.
    u8* next = mmStackPushAligned(&stack, 8, 256);
    Require(next);
    ExpectEq((uptr)next % 256, 0);
    Expect(next >= middle + Kilobytes(40));
    ExpectEq(g_TestPlatform.liveBlocks, 2);

    mmStackFree(&stack);
}

Test(MemoryFree)
{
    MemoryStack stack = {0};
    stack.blockSize = Kilobytes(64);
    for (u32 i = 0; i < 3; i += 1)
    {
        mmStackPush(&stack, Kilobytes(40));
    }
    ExpectEq(g_TestPlatform.liveBlocks, 3);

    mmStackFree(&stack);
    ExpectEq(g_TestPlatform.liveBlocks, 0);
    Expect(stack.block == 0);

    // NOTE: A freed stack is an empty stack again.
    Expect(mmStackPush(&stack, 8) != 0);
    mmStackFree(&stack);
}

Test(MemoryHugePushFails)
{
    MemoryStack stack = {0};
    mmStackPush(&stack, 8);
    uptr used = stack.block->used;

    // NOTE: Sizes that would wrap the address math must fail, not return memory that overlaps.
    Expect(mmStackPush(&stack, (uptr)-1) == 0);
    Expect(mmStackPush(&stack, (uptr)-1 - 8) == 0);
    Expect(mmStackPushAligned(&stack, (uptr)-1 - sizeof(MemoryBlock) + 1, 1) == 0);
    // NOTE: The largest size that passes the guard asks the platform for every byte, which it refuses.
    Expect(mmStackPushAligned(&stack, (uptr)-1 - sizeof(MemoryBlock), 1) == 0);
    ExpectEq(stack.block->used, used);
    ExpectEq(g_TestPlatform.liveBlocks, 1);

    mmStackFree(&stack);
}

Test(MemoryOutOfMemory)
{
    MemoryStack stack = {0};
    stack.blockSize = Kilobytes(64);
    u8* a = mmStackPush(&stack, Kilobytes(40));

    g_TestPlatform.outOfMemory = 1;
    Expect(mmStackPush(&stack, Kilobytes(40)) == 0);
    // NOTE: A push that still fits the current block needs no new pages.
    Expect(mmStackPush(&stack, 16) != 0);
    g_TestPlatform.outOfMemory = 0;

    Require(a);
    ExpectEq(g_TestPlatform.liveBlocks, 1);
    mmStackFree(&stack);
}
