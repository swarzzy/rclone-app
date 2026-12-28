#include "Memory.h"
#include "Platform.h"

MemoryStack mmStackCreate(void* memory, uptr size)
{
    MemoryStack stack = {0};
    if (memory)
    {
        stack.memory = memory;
        stack.size = size;
        stack.committed = size;
    }
    return stack;
}

MemoryStack mmStackReserve(uptr size)
{
    MemoryStack stack = {0};
    stack.memory = sysReservePages(size);
    if (stack.memory)
    {
        stack.size = size;
    }
    return stack;
}

void* mmStackPushAligned(MemoryStack* stack, uptr size, uptr alignment)
{
    Assert(alignment != 0 && (alignment & (alignment - 1)) == 0);

    uptr top = (uptr)stack->memory + stack->used;
    uptr padding = (alignment - (top & (alignment - 1))) & (alignment - 1);
    uptr room = stack->size - stack->used;
    // NOTE: Compared by subtraction, so a huge size cannot wrap around and look like it fits.
    if (padding > room || size > room - padding)
    {
        return 0;
    }

    uptr end = stack->used + padding + size;
    if (end > stack->committed)
    {
        // NOTE: end <= stack->size, a real reserve, so rounding up can't wrap.
        uptr commitEnd = (end + MM_COMMIT_STEP - 1) & ~(MM_COMMIT_STEP - 1);
        if (commitEnd > stack->size)
        {
            commitEnd = stack->size;
        }
        b32 isCommitted = sysCommitPages(stack->memory + stack->committed, commitEnd - stack->committed);
        if (!isCommitted)
        {
            return 0;
        }
        stack->committed = commitEnd;
    }

    stack->used = end;
    return (void*)(top + padding);
}

void* mmStackPush(MemoryStack* stack, uptr size)
{
    return mmStackPushAligned(stack, size, MM_DEFAULT_ALIGNMENT);
}

MemoryScopeHooks g_MemoryScopeHooks;

MemoryStackMark _mmStackGetMark(MemoryStack* stack, const char* subsystem, const char* name)
{
    MemoryStackMark mark = {0};
    mark.used = stack->used;
    if (g_MemoryScopeHooks.onMark)
    {
        g_MemoryScopeHooks.onMark(stack, subsystem, name, mark.used);
    }
    return mark;
}

void mmStackRewind(MemoryStack* stack, MemoryStackMark mark)
{
    Assert(mark.used <= stack->used);
    if (mark.used <= stack->used)
    {
        stack->used = mark.used;
        if (g_MemoryScopeHooks.onRewind)
        {
            g_MemoryScopeHooks.onRewind(stack, stack->used);
        }
    }
}

struct BlockHeader
{
    BlockHeader* nextFreeBlock;
    b32 isInUse;
    b32 isCommitted;
};

BlockAllocator mmCreateBlockAllocator(uptr allocationSize, uptr maxSize, uptr systemPageSize)
{
    BlockAllocator blocks = {0};
    // NOTE: A power of two lets a shift convert byte offsets to block indices.
    if (!allocationSize || (allocationSize & (allocationSize - 1)))
    {
        InvalidPath;
        return blocks;
    }
    // NOTE: Decommitting one block must never touch a neighbor's pages.
    if (!systemPageSize || allocationSize % systemPageSize)
    {
        InvalidPath;
        return blocks;
    }
    // NOTE: The reservation must hold a whole number of blocks, at least one.
    if (!maxSize || maxSize % allocationSize)
    {
        InvalidPath;
        return blocks;
    }

    u8* base = sysReservePages(maxSize);
    if (!base)
    {
        return blocks;
    }
    blocks.headers = mmStackReserve(maxSize / allocationSize * sizeof(BlockHeader));
    if (!blocks.headers.memory)
    {
        sysFreePages(base);
        return blocks;
    }

    blocks.base = base;
    blocks.blockSize = allocationSize;
    // NOTE: Count halvings to find the shift where 1 << blockShift equals blockSize.
    while (allocationSize > 1)
    {
        blocks.blockShift += 1;
        allocationSize >>= 1;
    }
    return blocks;
}

static u8* mmGetBlockAddress(BlockAllocator* blocks, BlockHeader* header)
{
    // NOTE: Header i describes block i. Pointer subtraction counts headers, then the shift gives bytes.
    uptr index = header - (BlockHeader*)blocks->headers.memory;
    return blocks->base + (index << blocks->blockShift);
}

void* mmBlockAlloc(BlockAllocator* blocks)
{
    if (!blocks->freeList)
    {
        BlockHeader* header = mmStackPushAligned(&blocks->headers, sizeof(BlockHeader), _Alignof(BlockHeader));
        if (!header)
        {
            return 0;
        }
        // NOTE: Fresh headers are zeroed by the OS. Keep the slot even if commit fails.
        blocks->freeList = header;
    }

    BlockHeader* header = blocks->freeList;
    u8* block = mmGetBlockAddress(blocks, header);
    if (!header->isCommitted)
    {
        b32 isCommitted = sysCommitPages(block, blocks->blockSize);
        if (!isCommitted)
        {
            return 0;
        }
        header->isCommitted = 1;
        blocks->blockCount += 1;
    }

    blocks->freeList = header->nextFreeBlock;
    header->isInUse = 1;
    return block;
}

void mmBlockFree(BlockAllocator* blocks, void* block)
{
    uptr offset = (uptr)block - (uptr)blocks->base;
    uptr index = offset >> blocks->blockShift;
    if (index >= blocks->headers.used / sizeof(BlockHeader) || (offset & (blocks->blockSize - 1)))
    {
        InvalidPath;
        return;
    }

    BlockHeader* header = (BlockHeader*)blocks->headers.memory + index;
    Assert(header->isInUse);
    if (!header->isInUse)
    {
        return;
    }

    header->isInUse = 0;
    header->nextFreeBlock = blocks->freeList;
    blocks->freeList = header;
}

void mmBlocksPurge(BlockAllocator* blocks)
{
    for (BlockHeader* header = blocks->freeList; header; header = header->nextFreeBlock)
    {
        if (header->isCommitted)
        {
            u8* block = mmGetBlockAddress(blocks, header);
            sysDecommitPages(block, blocks->blockSize);
            header->isCommitted = 0;
            blocks->blockCount -= 1;
        }
    }
}

void mmReleaseBlockAllocator(BlockAllocator* blocks)
{
    if (blocks->base)
    {
        sysFreePages(blocks->base);
        sysFreePages(blocks->headers.memory);
        BlockAllocator empty = {0};
        *blocks = empty;
    }
}
