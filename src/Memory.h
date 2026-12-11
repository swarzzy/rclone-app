#pragma once

// Stack allocator: a bump allocator over one fixed-size block the caller owns
// (platformAllocPages, or any buffer). It never grows.
//
//     MemoryStack scratch = mmStackCreate(platformAllocPages(Megabytes(4)), Megabytes(4));
//     MemoryStackMark mark = mmStackGetMark(&scratch);
//     u8* text = mmStackPush(&scratch, 256);
//     mmStackRewind(&scratch, mark);
//
// Pushed memory is not zeroed. A zeroed MemoryStack has no memory, so every push fails.

#include "Base.h"

#define MM_DEFAULT_ALIGNMENT 16

typedef struct MemoryStack
{
    u8* memory;
    uptr size;
    uptr used;
} MemoryStack;

// A position in a stack. The zero mark is the empty stack.
typedef struct MemoryStackMark
{
    uptr used;
} MemoryStackMark;

MemoryStack mmStackCreate(void* memory, uptr size);
// Returns 0 when the push does not fit.
void* mmStackPushAligned(MemoryStack* stack, uptr size, uptr alignment);
void* mmStackPush(MemoryStack* stack, uptr size);
MemoryStackMark mmStackGetMark(MemoryStack* stack);
// A mark already rewound past is a programmer error caught only by Assert.
void mmStackRewind(MemoryStack* stack, MemoryStackMark mark);
