#define MM_SCOPE_NAME "Memory"

// Memory allocator tests, over caller buffers and reserved pages.

#include <setjmp.h>

Test(MemoryPushAlignment)
{
    _Alignas(64) u8 buffer[1024];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));

    u8* first = mmStackPushAligned(&stack, 1, 1);
    u8* second = mmStackPush(&stack, 3);
    u8* third = mmStackPushAligned(&stack, 8, 64);
    u8* fourth = mmStackPushAligned(&stack, 1, 1);
    Require(first && second && third && fourth);

    Expect(first == buffer);
    ExpectEq(second - buffer, MM_DEFAULT_ALIGNMENT);
    ExpectEq(third - buffer, 64);
    ExpectEq(fourth - buffer, 72);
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
    u8* first = mmStackPush(&stack, 4);
    Require(first);
    Expect(first == raw + 16);
    ExpectEq(stack.used, 15 + 4);

    u8* second = mmStackPushAligned(&stack, 1, 64);
    Expect(second == raw + 64);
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

    u8* first = mmStackPush(&stack, 1);
    Require(first);
    first[0] = 1;
    ExpectEq(stack.committed, MM_COMMIT_STEP);
    Expect(testIsCommitted(stack.memory + MM_COMMIT_STEP - 1));
    Expect(!testIsCommitted(stack.memory + MM_COMMIT_STEP));

    // NOTE: A push across the committed end commits up to the next step past it.
    u8* second = mmStackPush(&stack, MM_COMMIT_STEP);
    Require(second);
    second[MM_COMMIT_STEP - 1] = 1;
    ExpectEq(stack.committed, 2 * MM_COMMIT_STEP);
    Expect(!testIsCommitted(stack.memory + 2 * MM_COMMIT_STEP));

    // NOTE: Rewind keeps the pages, and the whole reserve is usable, nothing past it.
    MemoryStackMark empty = {0};
    mmStackRewind(&stack, empty);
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
    u8* bytes = mmStackPush(&stack, size);
    Require(bytes);
    bytes[size - 1] = 1;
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

typedef struct MemoryHookCalls
{
    u32 markCount;
    u32 rewindCount;
    const char* subsystem;
    const char* name;
    uptr used;
} MemoryHookCalls;

static MemoryHookCalls g_MemoryHookCalls;

static void testCountMemoryMark(const MemoryStack* stack, const char* subsystem, const char* name, uptr used)
{
    (void)stack;
    g_MemoryHookCalls.markCount += 1;
    g_MemoryHookCalls.subsystem = subsystem;
    g_MemoryHookCalls.name = name;
    g_MemoryHookCalls.used = used;
}

static void testCountMemoryRewind(const MemoryStack* stack, uptr used)
{
    (void)stack;
    g_MemoryHookCalls.rewindCount += 1;
    g_MemoryHookCalls.used = used;
}

Test(MemoryScopeHooks)
{
    u8 buffer[256];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    MemoryHookCalls none = {0};
    g_MemoryHookCalls = none;
    // NOTE: No hooks: marks and rewinds work as before.
    MemoryStackMark mark = mmStackGetMark(&stack);
    mmStackRewind(&stack, mark);
    ExpectEq(g_MemoryHookCalls.markCount, 0);

    g_MemoryScopeHooks.onMark = testCountMemoryMark;
    g_MemoryScopeHooks.onRewind = testCountMemoryRewind;
    mmStackPush(&stack, 32);
    mark = mmStackGetMarkNamed(&stack, "scope");
    ExpectEq(g_MemoryHookCalls.markCount, 1);
    Expect(g_MemoryHookCalls.name && strcmp(g_MemoryHookCalls.name, "scope") == 0);
    ExpectEq(g_MemoryHookCalls.used, 32);
    mmStackPush(&stack, 16);
    mmStackRewind(&stack, mark);
    ExpectEq(g_MemoryHookCalls.rewindCount, 1);
    ExpectEq(g_MemoryHookCalls.used, 32);
    mmStackGetMark(&stack);
    Expect(strcmp(g_MemoryHookCalls.subsystem, "Memory") == 0);
    Expect(!g_MemoryHookCalls.name);
    g_MemoryScopeHooks.onMark = 0;
    g_MemoryScopeHooks.onRewind = 0;
}

static uptr testGetPageSize(void)
{
    SYSTEM_INFO info = {0};
    GetSystemInfo(&info);
    return info.dwPageSize;
}

static b32 testIsPageFree(void* address)
{
    MEMORY_BASIC_INFORMATION info = {0};
    VirtualQuery(address, &info, sizeof(info));
    return info.State == MEM_FREE;
}

Test(MemoryBlockCreateIsLazy)
{
    uptr reserveCallCount = g_TestPageReserveCallCount;
    uptr pageSize = testGetPageSize();
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, Megabytes(4), pageSize);
    ExpectEq(g_TestPageReserveCallCount, reserveCallCount + 2);
    ExpectEq(blocks.blockSize, pageSize);
    ExpectEq(blocks.blockCount, 0);
    Require(blocks.base && blocks.headers.memory);
    Expect(!testIsCommitted(blocks.base));
    Expect(!testIsCommitted(blocks.headers.memory));
    u8* base = blocks.base;
    u8* headers = blocks.headers.memory;
    mmReleaseBlockAllocator(&blocks);
    Expect(testIsPageFree(base));
    Expect(testIsPageFree(headers));
    Expect(!mmBlockAlloc(&blocks));
}

Test(MemoryBlockZeroIsEmpty)
{
    uptr reserveCallCount = g_TestPageReserveCallCount;
    BlockAllocator blocks = {0};
    Expect(!mmBlockAlloc(&blocks));
    mmBlocksPurge(&blocks);
    ExpectEq(g_TestPageReserveCallCount, reserveCallCount);
    ExpectEq(blocks.blockCount, 0);
    Expect(!blocks.freeList);
}

Test(MemoryBlockPageLayout)
{
    uptr pageSize = testGetPageSize();
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, Megabytes(4), pageSize);
    u8* block = mmBlockAlloc(&blocks);
    Require(block);

    MEMORY_BASIC_INFORMATION info = {0};
    Require(VirtualQuery(block, &info, sizeof(info)));
    ExpectEq(info.State, MEM_COMMIT);
    Expect(info.BaseAddress == info.AllocationBase);
    ExpectEq(info.RegionSize, pageSize);
    ExpectEq((uptr)block - (uptr)info.AllocationBase, 0);
    ExpectEq((uptr)block % pageSize, 0);

    memset(block, 42, blocks.blockSize);
    mmBlockFree(&blocks, block);
    Expect(testIsCommitted(block));
    mmBlocksPurge(&blocks);
    Expect(!testIsCommitted(block));
    Require(mmBlockAlloc(&blocks) == block);
    ExpectEq(block[0], 0);
    mmReleaseBlockAllocator(&blocks);
}

Test(MemoryBlockReuseOrder)
{
    BlockAllocator blocks = mmCreateBlockAllocator(testGetPageSize(), Megabytes(4), testGetPageSize());
    u8* first = mmBlockAlloc(&blocks);
    u8* second = mmBlockAlloc(&blocks);
    Require(first && second && first != second);
    first[0] = 17;
    second[0] = 42;

    mmBlockFree(&blocks, first);
    mmBlockFree(&blocks, second);
    uptr reserveCallCount = g_TestPageReserveCallCount;
    Require(mmBlockAlloc(&blocks) == second);
    Require(mmBlockAlloc(&blocks) == first);
    ExpectEq(first[0], 17);
    ExpectEq(second[0], 42);
    ExpectEq(g_TestPageReserveCallCount, reserveCallCount);
    ExpectEq(blocks.blockCount, 2);
    Expect(!blocks.freeList);

    mmBlockFree(&blocks, first);
    mmBlockFree(&blocks, second);
    mmReleaseBlockAllocator(&blocks);
}

Test(MemoryBlockInUseFlag)
{
    BlockAllocator blocks = mmCreateBlockAllocator(testGetPageSize(), Megabytes(4), testGetPageSize());
    u8* block = mmBlockAlloc(&blocks);
    Require(block);
    BlockHeader* header = (BlockHeader*)blocks.headers.memory;
    Expect(header->isInUse);

    mmBlockFree(&blocks, block);
    Expect(!header->isInUse);
    Require(mmBlockAlloc(&blocks) == block);
    Expect(header->isInUse);

    mmBlockFree(&blocks, block);
    mmReleaseBlockAllocator(&blocks);
}

static jmp_buf g_TestBadFreeJump;

static LONG CALLBACK testCatchBadFree(EXCEPTION_POINTERS* exception)
{
    if (exception->ExceptionRecord->ExceptionCode == EXCEPTION_BREAKPOINT)
    {
        longjmp(g_TestBadFreeJump, 1);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// Frees and reports whether an Assert fired. Debug asserts; release has no asserts.
static b32 testDoesBlockFreeAssert(BlockAllocator* blocks, void* block)
{
    b32 hasAsserted = 0;
    void* handler = AddVectoredExceptionHandler(1, testCatchBadFree);
    if (setjmp(g_TestBadFreeJump) == 0)
    {
        mmBlockFree(blocks, block);
    }
    else
    {
        hasAsserted = 1;
    }
    RemoveVectoredExceptionHandler(handler);
    return hasAsserted;
}

Test(MemoryBlockBadFreeIgnored)
{
    BlockAllocator allocatorA = mmCreateBlockAllocator(testGetPageSize(), Megabytes(4), testGetPageSize());
    BlockAllocator allocatorB = mmCreateBlockAllocator(testGetPageSize(), Megabytes(4), testGetPageSize());
    u8* blockA = mmBlockAlloc(&allocatorA);
    u8* blockB = mmBlockAlloc(&allocatorB);
    Require(blockA && blockB);
    BlockHeader* headerA = (BlockHeader*)allocatorA.headers.memory;
    BlockHeader* headerB = (BlockHeader*)allocatorB.headers.memory;
    ExpectEq(testDoesBlockFreeAssert(&allocatorA, blockA + 1), BUILD_DEBUG);
    ExpectEq(testDoesBlockFreeAssert(&allocatorA, blockA + allocatorA.blockSize), BUILD_DEBUG);
    mmBlockFree(&allocatorA, blockA);

    // NOTE: Double free.
    ExpectEq(testDoesBlockFreeAssert(&allocatorA, blockA), BUILD_DEBUG);
    Expect(allocatorA.freeList == headerA);
    Expect(!headerA->nextFreeBlock);
    Expect(!headerA->isInUse);

    // NOTE: A block of another allocator.
    ExpectEq(testDoesBlockFreeAssert(&allocatorA, blockB), BUILD_DEBUG);
    Expect(allocatorA.freeList == headerA);
    Expect(!headerA->nextFreeBlock);
    Expect(headerB->isInUse);
    ExpectEq(allocatorA.blockCount, 1);

    mmBlockFree(&allocatorB, blockB);
    Expect(allocatorB.freeList == headerB);
    mmReleaseBlockAllocator(&allocatorA);
    mmReleaseBlockAllocator(&allocatorB);
    ExpectEq(allocatorA.blockCount, 0);
    ExpectEq(allocatorB.blockCount, 0);
}

Test(MemoryBlockCountAndPurge)
{
    BlockAllocator blocks = mmCreateBlockAllocator(testGetPageSize(), Megabytes(4), testGetPageSize());
    void* freed = mmBlockAlloc(&blocks);
    ExpectEq(blocks.blockCount, 1);
    u8* live = mmBlockAlloc(&blocks);
    Require(freed && live);
    ExpectEq(blocks.blockCount, 2);
    live[0] = 42;

    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 2);
    mmBlockFree(&blocks, freed);
    ExpectEq(blocks.blockCount, 2);
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 1);
    Expect(blocks.freeList);
    Expect(!testIsCommitted(freed));
    ExpectEq(live[0], 42);

    void* again = mmBlockAlloc(&blocks);
    Require(again == freed);
    ExpectEq(blocks.blockCount, 2);
    mmBlockFree(&blocks, again);
    mmBlockFree(&blocks, live);
    mmBlocksPurge(&blocks);
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 0);
    mmReleaseBlockAllocator(&blocks);
}

Test(MemoryBlockManyIndependentPages)
{
    uptr pageSize = testGetPageSize();
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, Megabytes(4), pageSize);
    u8* pages[512] = {0};
    for (uptr i = 0; i < ArrayCount(pages); i += 1)
    {
        pages[i] = mmBlockAlloc(&blocks);
        Require(pages[i]);
        memset(pages[i], (i32)i + 1, blocks.blockSize);
    }

    for (uptr i = 0; i < ArrayCount(pages); i += 1)
    {
        for (uptr j = 0; j < blocks.blockSize; j += 1)
        {
            Require(pages[i][j] == (u8)(i + 1));
        }
        mmBlockFree(&blocks, pages[i]);
    }
    ExpectEq(blocks.blockCount, ArrayCount(pages));
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 0);
    mmReleaseBlockAllocator(&blocks);
    for (uptr i = 0; i < ArrayCount(pages); i += 1)
    {
        Expect(testIsPageFree(pages[i]));
    }
}

Test(MemoryBlockReserveFails)
{
    g_TestFailingPageReserveCall = g_TestPageReserveCallCount + 1;
    BlockAllocator blocks = mmCreateBlockAllocator(testGetPageSize(), Megabytes(4), testGetPageSize());
    Expect(!blocks.base && !blocks.headers.memory);
    Expect(!mmBlockAlloc(&blocks));

    g_TestFailingPageReserveCall = g_TestPageReserveCallCount + 2;
    blocks = mmCreateBlockAllocator(testGetPageSize(), Megabytes(4), testGetPageSize());
    g_TestFailingPageReserveCall = 0;
    Expect(testIsPageFree(g_TestLastPageReserve));
    Expect(!blocks.base && !blocks.headers.memory);
    Expect(!mmBlockAlloc(&blocks));
}

Test(MemoryBlockCommitFails)
{
    BlockAllocator blocks = mmCreateBlockAllocator(testGetPageSize(), Megabytes(4), testGetPageSize());
    g_TestShouldFailPageCommit = 1;
    void* first = mmBlockAlloc(&blocks);
    g_TestShouldFailPageCommit = 0;
    Expect(!first);
    ExpectEq(blocks.blockCount, 0);
    void* live = mmBlockAlloc(&blocks);
    Require(live);

    g_TestShouldFailPageCommit = 1;
    void* failed = mmBlockAlloc(&blocks);
    g_TestShouldFailPageCommit = 0;
    Expect(!failed);
    ExpectEq(blocks.blockCount, 1);
    Expect(!testIsCommitted(blocks.base + blocks.blockSize));

    mmBlockFree(&blocks, live);
    g_TestShouldFailPageCommit = 1;
    void* reused = mmBlockAlloc(&blocks);
    g_TestShouldFailPageCommit = 0;
    Require(reused == live);
    ExpectEq(blocks.blockCount, 1);

    void* again = mmBlockAlloc(&blocks);
    Require(again && again != live);
    ExpectEq(blocks.blockCount, 2);
    mmBlockFree(&blocks, reused);
    mmBlockFree(&blocks, again);
    mmReleaseBlockAllocator(&blocks);
}

Test(MemoryBlockLimit)
{
    uptr pageSize = testGetPageSize();
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, 2 * pageSize, pageSize);
    Require(mmBlockAlloc(&blocks) == blocks.base);
    Require(mmBlockAlloc(&blocks) == blocks.base + pageSize);
    Expect(!mmBlockAlloc(&blocks));
    mmBlockFree(&blocks, blocks.base);
    Expect(mmBlockAlloc(&blocks) == blocks.base);
    mmReleaseBlockAllocator(&blocks);
}

// Creates an allocator and reports whether an Assert fired. Debug asserts; release has no asserts.
static b32 testDoesBlockCreateAssert(uptr allocationSize, uptr maxSize, uptr systemPageSize)
{
    b32 hasAsserted = 0;
    void* handler = AddVectoredExceptionHandler(1, testCatchBadFree);
    if (setjmp(g_TestBadFreeJump) == 0)
    {
        BlockAllocator blocks = mmCreateBlockAllocator(allocationSize, maxSize, systemPageSize);
        mmReleaseBlockAllocator(&blocks);
    }
    else
    {
        hasAsserted = 1;
    }
    RemoveVectoredExceptionHandler(handler);
    return hasAsserted;
}

Test(MemoryBlockSizeIsPageMultiple)
{
    uptr pageSize = testGetPageSize();
    ExpectEq(testDoesBlockCreateAssert(pageSize / 2, pageSize, pageSize), BUILD_DEBUG);
    ExpectEq(testDoesBlockCreateAssert(3 * pageSize, 6 * pageSize, pageSize), BUILD_DEBUG);
    ExpectEq(testDoesBlockCreateAssert(2 * pageSize, 3 * pageSize, pageSize), BUILD_DEBUG);
    ExpectEq(testDoesBlockCreateAssert(Kilobytes(64), Megabytes(4), pageSize), 0);

    // NOTE: A block of several pages is one committed region.
    BlockAllocator blocks = mmCreateBlockAllocator(Kilobytes(64), Megabytes(4), pageSize);
    ExpectEq(blocks.blockSize, Kilobytes(64));
    u8* block = mmBlockAlloc(&blocks);
    Require(block);
    MEMORY_BASIC_INFORMATION info = {0};
    Require(VirtualQuery(block, &info, sizeof(info)));
    ExpectEq(info.State, MEM_COMMIT);
    ExpectEq(info.RegionSize, Kilobytes(64));
    ExpectEq((uptr)block - (uptr)info.AllocationBase, 0);
    mmBlockFree(&blocks, block);
    mmReleaseBlockAllocator(&blocks);
}

#undef MM_SCOPE_NAME
