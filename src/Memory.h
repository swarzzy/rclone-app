#pragma once

// Stack allocator: a bump allocator over a chain of blocks from the platform layer.
// A push that does not fit grabs a new block. A zeroed MemoryStack is a valid empty stack.
//
//     MemoryStackMark mark = mmStackGetMark(&scratch);
//     u8* text = mmStackPush(&scratch, 256);
//     mmStackRewind(&scratch, mark);
//
// Pushed memory is not zeroed.

#include "Base.h"

// NOTE: Size of a new block when stack->blockSize is 0. A bigger push gets a block of its own size.
#define MM_DEFAULT_BLOCK_SIZE Megabytes(1)
#define MM_DEFAULT_ALIGNMENT 16

typedef struct MemoryBlock
{
    struct MemoryBlock* prev;
    uptr size; // Bytes after the header.
    uptr used;
} MemoryBlock;

typedef struct MemoryStack
{
    MemoryBlock* block; // Newest block, 0 before the first push.
    uptr blockSize;
} MemoryStack;

// A position in a stack. The zero mark is the empty stack.
typedef struct MemoryStackMark
{
    MemoryBlock* block;
    uptr used;
} MemoryStackMark;

// Returns 0 when the size overflows or the platform is out of memory.
void* mmStackPushAligned(MemoryStack* stack, uptr size, uptr alignment);
void* mmStackPush(MemoryStack* stack, uptr size);
MemoryStackMark mmStackGetMark(MemoryStack* stack);
// Frees the blocks pushed after the mark. Rewinding to the zero mark keeps the oldest block, so a
// scratch stack rewound every frame does not go back to the OS every frame. A mark already
// rewound past, or from another stack, is a programmer error caught only by Assert.
void mmStackRewind(MemoryStack* stack, MemoryStackMark mark);
// Returns every block to the platform.
void mmStackFree(MemoryStack* stack);
