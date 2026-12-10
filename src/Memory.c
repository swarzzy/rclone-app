#include "Memory.h"
#include "Platform.h"

static void* mmBlockPush(MemoryBlock* block, uptr size, uptr alignment)
{
    uptr top = (uptr)(block + 1) + block->used;
    uptr padding = (alignment - (top & (alignment - 1))) & (alignment - 1);
    uptr room = block->size - block->used;
    // NOTE: Compared by subtraction, so a huge size cannot wrap around and look like it fits.
    if (padding > room || size > room - padding)
    {
        return 0;
    }
    block->used += padding + size;
    return (void*)(top + padding);
}

void* mmStackPushAligned(MemoryStack* stack, uptr size, uptr alignment)
{
    Assert(alignment != 0 && (alignment & (alignment - 1)) == 0);

    if (stack->block)
    {
        void* result = mmBlockPush(stack->block, size, alignment);
        if (result)
        {
            return result;
        }
    }

    // NOTE: Room for the worst-case padding after the header too, so the push always fits the new block.
    uptr overhead = sizeof(MemoryBlock) + alignment - 1;
    if (size > (uptr)-1 - overhead)
    {
        return 0;
    }
    uptr blockSize = stack->blockSize ? stack->blockSize : MM_DEFAULT_BLOCK_SIZE;
    if (blockSize < size + overhead)
    {
        blockSize = size + overhead;
    }

    MemoryBlock* block = platformAllocPages(blockSize);
    if (!block)
    {
        return 0;
    }
    block->prev = stack->block;
    block->size = blockSize - sizeof(MemoryBlock);
    block->used = 0;
    stack->block = block;

    return mmBlockPush(block, size, alignment);
}

void* mmStackPush(MemoryStack* stack, uptr size)
{
    return mmStackPushAligned(stack, size, MM_DEFAULT_ALIGNMENT);
}

MemoryStackMark mmStackGetMark(MemoryStack* stack)
{
    MemoryStackMark mark = {0};
    mark.block = stack->block;
    mark.used = stack->block ? stack->block->used : 0;
    return mark;
}

void mmStackRewind(MemoryStack* stack, MemoryStackMark mark)
{
    while (stack->block && stack->block != mark.block && stack->block->prev)
    {
        MemoryBlock* prev = stack->block->prev;
        platformFreePages(stack->block);
        stack->block = prev;
    }

    if (stack->block)
    {
        // NOTE: Fails for a mark from another stack, or one already rewound past.
        Assert(mark.block == stack->block || mark.block == 0);
        Assert(mark.used <= stack->block->used);
        stack->block->used = mark.used;
    }
}

void mmStackFree(MemoryStack* stack)
{
    while (stack->block)
    {
        MemoryBlock* prev = stack->block->prev;
        platformFreePages(stack->block);
        stack->block = prev;
    }
}
