#pragma once

// Stack allocator: a bump allocator over one fixed-size block. mmStackReserve takes the block as
// reserved address space and commits pages as pushes reach them, so a stack can reserve far more
// than it will use. mmStackCreate takes a buffer the caller owns, all usable from the start.
//
//     MemoryStack stack = mmStackReserve(Gigabytes(1));
//     MemoryStackMark mark = mmStackGetMark(&stack);
//     u8* text = mmStackPush(&stack, 256);
//     mmStackRewind(&stack, mark);
//
// Scratch memory is a mark and a rewind on a stack that outlives the work, usually the frame stack.
// Rewind keeps pages committed. Pushed memory is not zeroed. A zeroed MemoryStack has no memory, so
// every push fails.
//
// Block allocator: each allocation is one system page. mmBlockReserve commits pages as blocks
// are needed. mmBlockCreate uses whole aligned pages within a caller-owned buffer. Freed blocks
// are reused in reverse free order before carving new ones. Allocations are not cleared.
// A zeroed MemoryBlock has no blocks, so every allocation fails.

#include "Base.h"

#define MM_DEFAULT_ALIGNMENT 16
#define MM_COMMIT_STEP Kilobytes(64)

typedef struct MemoryStack
{
    u8* memory;
    uptr size;
    uptr committed; // NOTE: Equals size for a caller's buffer.
    uptr used;
} MemoryStack;

// A position in a stack. The zero mark is the empty stack.
typedef struct MemoryStackMark
{
    uptr used;
} MemoryStackMark;

MemoryStack mmStackCreate(void* memory, uptr size);
// Free with sysFreePages(stack.memory).
MemoryStack mmStackReserve(uptr size);
// Returns 0 when the push does not fit or the OS can't commit the pages.
void* mmStackPushAligned(MemoryStack* stack, uptr size, uptr alignment);
void* mmStackPush(MemoryStack* stack, uptr size);
MemoryStackMark mmStackGetMark(MemoryStack* stack);
// A mark already rewound past is a programmer error caught only by Assert.
void mmStackRewind(MemoryStack* stack, MemoryStackMark mark);

typedef struct MemoryBlock
{
    u8* memory;
    uptr size;
    uptr used;
    uptr pageSize;
    void* freeList;
    b32 commitOnAlloc;
} MemoryBlock;

// Creation and reservation leave an empty allocator on failure.
b32 mmBlockCreate(void* memory, uptr size, MemoryBlock* outBlocks);
// Free with sysFreePages(blocks.memory).
b32 mmBlockReserve(uptr size, MemoryBlock* outBlocks);
// Clears outBlock when no block fits or the OS can't commit the page.
b32 mmBlockAlloc(MemoryBlock* blocks, u8** outBlock);
// Takes a live block from this allocator. Free keeps the page committed.
void mmBlockFree(MemoryBlock* blocks, void* block);
