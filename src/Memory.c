#include "Memory.h"
#include "Platform.h"

#include <string.h>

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
        if (!sysCommitPages(stack->memory + stack->committed, commitEnd - stack->committed))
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

MemoryStackMark mmStackGetMark(MemoryStack* stack)
{
    MemoryStackMark mark = {0};
    mark.used = stack->used;
    return mark;
}

void mmStackRewind(MemoryStack* stack, MemoryStackMark mark)
{
    Assert(mark.used <= stack->used);
    if (mark.used <= stack->used)
    {
        stack->used = mark.used;
    }
}

b32 mmBlockCreate(void* memory, uptr size, MemoryBlock* outBlocks)
{
    MemoryBlock blocks = {0};
    uptr pageSize = sysGetPageSize();
    uptr padding = (pageSize - (uptr)memory % pageSize) % pageSize;
    if (memory && padding <= size && size - padding >= pageSize)
    {
        blocks.memory = (u8*)memory + padding;
        blocks.size = size - padding;
        blocks.pageSize = pageSize;
    }
    *outBlocks = blocks;
    return blocks.memory != 0;
}

b32 mmBlockReserve(uptr size, MemoryBlock* outBlocks)
{
    MemoryBlock blocks = {0};
    uptr pageSize = sysGetPageSize();
    size -= size % pageSize;
    if (size)
    {
        blocks.memory = sysReservePages(size);
        if (blocks.memory)
        {
            blocks.size = size;
            blocks.pageSize = pageSize;
            blocks.commitOnAlloc = 1;
        }
    }
    *outBlocks = blocks;
    return blocks.memory != 0;
}

b32 mmBlockAlloc(MemoryBlock* blocks, u8** outBlock)
{
    *outBlock = 0;
    if (blocks->freeList)
    {
        void* block = blocks->freeList;
        memcpy(&blocks->freeList, block, sizeof(blocks->freeList));
        *outBlock = block;
        return 1;
    }
    if (!blocks->memory || blocks->size - blocks->used < blocks->pageSize)
    {
        return 0;
    }

    u8* block = blocks->memory + blocks->used;
    if (blocks->commitOnAlloc && !sysCommitPages(block, blocks->pageSize))
    {
        return 0;
    }
    blocks->used += blocks->pageSize;
    *outBlock = block;
    return 1;
}

void mmBlockFree(MemoryBlock* blocks, void* block)
{
    uptr offset = (uptr)block - (uptr)blocks->memory;
    Assert(block && offset < blocks->used && offset % blocks->pageSize == 0);

    // NOTE: A caller's buffer can be a byte array, so copy the link as bytes.
    memcpy(block, &blocks->freeList, sizeof(blocks->freeList));
    blocks->freeList = block;
}
