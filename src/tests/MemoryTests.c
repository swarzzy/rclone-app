// MemoryStack tests, over buffers on the C stack.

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

Test(MemoryScopes)
{
    u8 buffer[256];
    MemoryScope records[4] = {0};
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    stack.scopes = records;
    stack.scopeCapacity = ArrayCount(records);

    mmStackBeginScope(&stack, "outer");
    MemoryStackMark scratch = mmStackGetMark(&stack);
    mmStackBeginScope(&stack, "scratch");
    mmStackPushAligned(&stack, 1, 1);
    mmStackRewind(&stack, scratch);
    mmStackEndScope(&stack);
    ExpectEq(stack.scopeCount, 0);
    mmStackPushAligned(&stack, 10, 1);
    mmStackBeginScope(&stack, "child");
    mmStackPushAligned(&stack, 20, 1);
    MemoryStackMark mark = mmStackGetMark(&stack);
    mmStackPushAligned(&stack, 10, 1);
    mmStackEndScope(&stack);
    mmStackBeginScope(&stack, "discarded");
    mmStackPushAligned(&stack, 10, 1);
    mmStackEndScope(&stack);
    mmStackBeginScope(&stack, "resumed");
    mmStackRewind(&stack, mark);
    ExpectEq(stack.scopeCount, 1);
    ExpectEq(records[0].start, 10);
    ExpectEq(records[0].end, 30);
    mmStackPushAligned(&stack, 5, 1);
    mmStackEndScope(&stack);
    mmStackEndScope(&stack);
    Require(stack.scopeCount == 3);
    Expect(strcmp(records[0].name, "child") == 0);
    Expect(strcmp(records[1].name, "resumed") == 0);
    ExpectEq(records[1].start, 30);
    ExpectEq(records[1].end, 35);
    Expect(strcmp(records[2].name, "outer") == 0);
    ExpectEq(records[2].start, 0);
    ExpectEq(records[2].end, 35);

    mmStackRewind(&stack, mark);
    ExpectEq(stack.scopeCount, 2);
    Expect(strcmp(records[1].name, "outer") == 0);
    ExpectEq(records[1].end, 30);
}

Test(MemoryScopeCapacity)
{
    u8 buffer[16];
    MemoryScope records[1] = {0};
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    stack.scopes = records;
    stack.scopeCapacity = ArrayCount(records);
    for (u32 i = 0; i < 7; i += 1)
    {
        mmStackBeginScope(&stack, "outer");
    }
    mmStackBeginScope(&stack, "recorded");
    mmStackBeginScope(&stack, "ignored");
    mmStackBeginScope(&stack, "also ignored");
    mmStackPushAligned(&stack, 8, 1);
    mmStackEndScope(&stack);
    mmStackEndScope(&stack);
    ExpectEq(stack.scopeCount, 0);
    ExpectEq(stack.scopesDropped, 2);
    mmStackEndScope(&stack);
    for (u32 i = 0; i < 7; i += 1)
    {
        mmStackEndScope(&stack);
    }
    mmStackBeginScope(&stack, "empty");
    mmStackEndScope(&stack);
    ExpectEq(stack.scopeCount, 1);
    ExpectEq(stack.scopesDropped, 9);
    Expect(strcmp(records[0].name, "recorded") == 0);
    ExpectEq(records[0].end, 8);
}

Test(MemoryScopesDisabled)
{
    MemoryStack stack = {0};
    mmStackBeginScope(&stack, "ignored");
    mmStackRewind(&stack, mmStackGetMark(&stack));
    mmStackEndScope(&stack);
    ExpectEq(stack.scopeCount, 0);
    ExpectEq(stack.scopesDropped, 0);
}
