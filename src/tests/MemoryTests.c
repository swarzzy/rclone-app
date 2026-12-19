#define MM_SCOPE_NAME "Memory"

// Memory allocator tests, over caller buffers and reserved pages.

#include <setjmp.h>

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

typedef struct MemoryHookCalls
{
    u32 marks;
    u32 rewinds;
    const char* subsystem;
    const char* name;
    uptr used;
} MemoryHookCalls;

static MemoryHookCalls g_MemoryHookCalls;

static void memoryTestOnMark(const MemoryStack* stack, const char* subsystem, const char* name, uptr used)
{
    (void)stack;
    g_MemoryHookCalls.marks += 1;
    g_MemoryHookCalls.subsystem = subsystem;
    g_MemoryHookCalls.name = name;
    g_MemoryHookCalls.used = used;
}

static void memoryTestOnRewind(const MemoryStack* stack, uptr used)
{
    (void)stack;
    g_MemoryHookCalls.rewinds += 1;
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
    ExpectEq(g_MemoryHookCalls.marks, 0);

    g_MemoryScopeHooks.onMark = memoryTestOnMark;
    g_MemoryScopeHooks.onRewind = memoryTestOnRewind;
    mmStackPush(&stack, 32);
    mark = mmStackGetMarkNamed(&stack, "scope");
    ExpectEq(g_MemoryHookCalls.marks, 1);
    Expect(g_MemoryHookCalls.name && strcmp(g_MemoryHookCalls.name, "scope") == 0);
    ExpectEq(g_MemoryHookCalls.used, 32);
    mmStackPush(&stack, 16);
    mmStackRewind(&stack, mark);
    ExpectEq(g_MemoryHookCalls.rewinds, 1);
    ExpectEq(g_MemoryHookCalls.used, 32);
    mmStackGetMark(&stack);
    Expect(strcmp(g_MemoryHookCalls.subsystem, "Memory") == 0);
    Expect(!g_MemoryHookCalls.name);
    g_MemoryScopeHooks.onMark = 0;
    g_MemoryScopeHooks.onRewind = 0;
}

static uptr testPageSize(void)
{
    SYSTEM_INFO info = {0};
    GetSystemInfo(&info);
    return info.dwPageSize;
}

static b32 testPageIsFree(void* address)
{
    MEMORY_BASIC_INFORMATION info = {0};
    VirtualQuery(address, &info, sizeof(info));
    return info.State == MEM_FREE;
}

Test(MemoryBlockCreateIsLazy)
{
    uptr reserveCalls = g_TestPageReserveCalls;
    uptr pageSize = testPageSize();
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, pageSize);
    ExpectEq(g_TestPageReserveCalls, reserveCalls);
    ExpectEq(blocks.allocationSize, pageSize);
    ExpectEq(blocks.blockSize, pageSize - 128);
    ExpectEq(blocks.blockCount, 0);
    Expect(!blocks.freeList);
    Expect(blocks.id != 0);
}

Test(MemoryBlockZeroIsEmpty)
{
    uptr reserveCalls = g_TestPageReserveCalls;
    BlockAllocator blocks = {0};
    Expect(!mmBlockAlloc(&blocks));
    mmBlocksPurge(&blocks);
    ExpectEq(g_TestPageReserveCalls, reserveCalls);
    ExpectEq(blocks.blockCount, 0);
    Expect(!blocks.freeList);
}

Test(MemoryBlockPageLayout)
{
    uptr pageSize = testPageSize();
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, pageSize);
    u8* block = mmBlockAlloc(&blocks);
    Require(block);

    MEMORY_BASIC_INFORMATION info = {0};
    Require(VirtualQuery(block, &info, sizeof(info)));
    ExpectEq(info.State, MEM_COMMIT);
    Expect(info.BaseAddress == info.AllocationBase);
    ExpectEq(info.RegionSize, pageSize);
    ExpectEq((uptr)block - (uptr)info.AllocationBase, 128);
    ExpectEq((uptr)block % 128, 0);

    uptr usableSize = pageSize - 128;
    memset(block, 42, usableSize);
    mmBlockFree(&blocks, block);
    Expect(testIsCommitted(block));
    mmBlocksPurge(&blocks);
    Expect(testPageIsFree(block));
}

Test(MemoryBlockReuseOrder)
{
    BlockAllocator blocks = mmCreateBlockAllocator(testPageSize(), testPageSize());
    u8* first = mmBlockAlloc(&blocks);
    u8* second = mmBlockAlloc(&blocks);
    Require(first && second && first != second);
    first[0] = 17;
    second[0] = 42;

    mmBlockFree(&blocks, first);
    mmBlockFree(&blocks, second);
    uptr reserveCalls = g_TestPageReserveCalls;
    Require(mmBlockAlloc(&blocks) == second);
    Require(mmBlockAlloc(&blocks) == first);
    ExpectEq(first[0], 17);
    ExpectEq(second[0], 42);
    ExpectEq(g_TestPageReserveCalls, reserveCalls);
    ExpectEq(blocks.blockCount, 2);
    Expect(!blocks.freeList);

    mmBlockFree(&blocks, first);
    mmBlockFree(&blocks, second);
    mmBlocksPurge(&blocks);
}

Test(MemoryBlockInUseFlag)
{
    BlockAllocator blocks = mmCreateBlockAllocator(testPageSize(), testPageSize());
    u8* block = mmBlockAlloc(&blocks);
    Require(block);
    BlockHeader* header = (BlockHeader*)(block - MM_BLOCK_HEADER_SIZE);
    Expect(header->inUse);

    mmBlockFree(&blocks, block);
    Expect(!header->inUse);
    Require(mmBlockAlloc(&blocks) == block);
    Expect(header->inUse);

    mmBlockFree(&blocks, block);
    mmBlocksPurge(&blocks);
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
static b32 testBlockFreeAsserts(BlockAllocator* blocks, void* block)
{
    b32 asserted = 0;
    void* handler = AddVectoredExceptionHandler(1, testCatchBadFree);
    if (setjmp(g_TestBadFreeJump) == 0)
    {
        mmBlockFree(blocks, block);
    }
    else
    {
        asserted = 1;
    }
    RemoveVectoredExceptionHandler(handler);
    return asserted;
}

Test(MemoryBlockBadFreeIgnored)
{
    BlockAllocator a = mmCreateBlockAllocator(testPageSize(), testPageSize());
    BlockAllocator b = mmCreateBlockAllocator(testPageSize(), testPageSize());
    u8* blockA = mmBlockAlloc(&a);
    u8* blockB = mmBlockAlloc(&b);
    Require(blockA && blockB);
    BlockHeader* headerA = (BlockHeader*)(blockA - MM_BLOCK_HEADER_SIZE);
    BlockHeader* headerB = (BlockHeader*)(blockB - MM_BLOCK_HEADER_SIZE);
    mmBlockFree(&a, blockA);

    // NOTE: Double free.
    ExpectEq(testBlockFreeAsserts(&a, blockA), BUILD_DEBUG);
    Expect(a.freeList == headerA);
    Expect(!headerA->next);
    Expect(!headerA->inUse);

    // NOTE: A block of another allocator.
    ExpectEq(testBlockFreeAsserts(&a, blockB), BUILD_DEBUG);
    Expect(a.freeList == headerA);
    Expect(!headerA->next);
    Expect(headerB->inUse);
    ExpectEq(a.blockCount, 1);

    mmBlockFree(&b, blockB);
    Expect(b.freeList == headerB);
    mmBlocksPurge(&a);
    mmBlocksPurge(&b);
    ExpectEq(a.blockCount, 0);
    ExpectEq(b.blockCount, 0);
}

Test(MemoryBlockCountAndPurge)
{
    BlockAllocator blocks = mmCreateBlockAllocator(testPageSize(), testPageSize());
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
    Expect(!blocks.freeList);
    Expect(testPageIsFree(freed));
    ExpectEq(live[0], 42);

    void* again = mmBlockAlloc(&blocks);
    Require(again);
    ExpectEq(blocks.blockCount, 2);
    mmBlockFree(&blocks, again);
    mmBlockFree(&blocks, live);
    mmBlocksPurge(&blocks);
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 0);
    Expect(!blocks.freeList);
}

Test(MemoryBlockManyIndependentPages)
{
    uptr pageSize = testPageSize();
    uptr usableSize = pageSize - 128;
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, pageSize);
    u8* pages[64] = {0};
    for (uptr i = 0; i < ArrayCount(pages); i += 1)
    {
        pages[i] = mmBlockAlloc(&blocks);
        Require(pages[i]);
        memset(pages[i], (i32)i + 1, usableSize);
    }

    for (uptr i = 0; i < ArrayCount(pages); i += 1)
    {
        for (uptr j = 0; j < usableSize; j += 1)
        {
            Require(pages[i][j] == i + 1);
        }
        mmBlockFree(&blocks, pages[i]);
    }
    ExpectEq(blocks.blockCount, ArrayCount(pages));
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 0);
    Expect(!blocks.freeList);
    for (uptr i = 0; i < ArrayCount(pages); i += 1)
    {
        Expect(testPageIsFree(pages[i]));
    }
}

Test(MemoryBlockReserveFails)
{
    BlockAllocator blocks = mmCreateBlockAllocator(testPageSize(), testPageSize());
    g_TestFailPageReserve = 1;
    void* failed = mmBlockAlloc(&blocks);
    g_TestFailPageReserve = 0;
    Expect(!failed);
    ExpectEq(blocks.blockCount, 0);
    Expect(!blocks.freeList);

    void* block = mmBlockAlloc(&blocks);
    Require(block);
    mmBlockFree(&blocks, block);
    mmBlocksPurge(&blocks);
}

Test(MemoryBlockCommitFails)
{
    BlockAllocator blocks = mmCreateBlockAllocator(testPageSize(), testPageSize());
    void* live = mmBlockAlloc(&blocks);
    Require(live);

    g_TestFailPageCommit = 1;
    void* failed = mmBlockAlloc(&blocks);
    g_TestFailPageCommit = 0;
    Expect(!failed);
    ExpectEq(blocks.blockCount, 1);
    Expect(!blocks.freeList);
    Expect(g_TestLastPageReserve && testPageIsFree(g_TestLastPageReserve));

    mmBlockFree(&blocks, live);
    g_TestFailPageCommit = 1;
    void* reused = mmBlockAlloc(&blocks);
    g_TestFailPageCommit = 0;
    Require(reused == live);
    ExpectEq(blocks.blockCount, 1);

    void* again = mmBlockAlloc(&blocks);
    Require(again && again != live);
    ExpectEq(blocks.blockCount, 2);
    mmBlockFree(&blocks, reused);
    mmBlockFree(&blocks, again);
    mmBlocksPurge(&blocks);
}

Test(MemoryBlockIdsDiffer)
{
    uptr pageSize = testPageSize();
    BlockAllocator first = mmCreateBlockAllocator(pageSize, pageSize);
    BlockAllocator second = mmCreateBlockAllocator(pageSize, pageSize);
    Expect(first.id && second.id && first.id != second.id);
}

// Creates an allocator and reports whether an Assert fired. Debug asserts; release has no asserts.
static b32 testBlockCreateAsserts(uptr allocationSize, uptr systemPageSize)
{
    b32 asserted = 0;
    void* handler = AddVectoredExceptionHandler(1, testCatchBadFree);
    if (setjmp(g_TestBadFreeJump) == 0)
    {
        mmCreateBlockAllocator(allocationSize, systemPageSize);
    }
    else
    {
        asserted = 1;
    }
    RemoveVectoredExceptionHandler(handler);
    return asserted;
}

Test(MemoryBlockSizeIsPageMultiple)
{
    uptr pageSize = testPageSize();
    ExpectEq(testBlockCreateAsserts(pageSize + pageSize / 2, pageSize), BUILD_DEBUG);
    ExpectEq(testBlockCreateAsserts(Kilobytes(64), pageSize), 0);

    // NOTE: A block of several pages is one committed region, the header at its start.
    BlockAllocator blocks = mmCreateBlockAllocator(Kilobytes(64), pageSize);
    ExpectEq(blocks.blockSize, Kilobytes(64) - 128);
    u8* block = mmBlockAlloc(&blocks);
    Require(block);
    MEMORY_BASIC_INFORMATION info = {0};
    Require(VirtualQuery(block, &info, sizeof(info)));
    ExpectEq(info.State, MEM_COMMIT);
    ExpectEq(info.RegionSize, Kilobytes(64));
    ExpectEq((uptr)block - (uptr)info.AllocationBase, 128);
    mmBlockFree(&blocks, block);
    mmBlocksPurge(&blocks);
}

#undef MM_SCOPE_NAME
