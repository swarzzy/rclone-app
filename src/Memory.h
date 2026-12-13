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
// To track named allocations, set scopes and scopeCapacity once to a caller-owned record buffer.
// Pair mmStackBeginScope and mmStackEndScope, including across rewinds. Names must outlive the records.
// End records nonempty scopes in close order. Later containing ranges are parents, including equal ranges.
// Rewind drops records starting at or above the mark, trims ends crossing it, and clamps open starts to it.
// Excess nesting and nonempty records omitted when the buffer is full count in scopesDropped.
// Pushes do no tracking work.

#include "Base.h"

#define MM_DEFAULT_ALIGNMENT 16
#define MM_COMMIT_STEP Kilobytes(64)

typedef struct MemoryScope
{
    const char* name;
    uptr start;
    uptr end;
} MemoryScope;

typedef struct MemoryOpenScope
{
    const char* name;
    uptr start;
} MemoryOpenScope;

typedef struct MemoryStack
{
    u8* memory;
    uptr size;
    uptr committed; // NOTE: Equals size for a caller's buffer.
    uptr used;
    MemoryScope* scopes;
    u32 scopeCapacity;
    u32 scopeCount;
    MemoryOpenScope openScopes[8];
    u32 scopeDepth;
    u32 scopesDropped;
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
void mmStackBeginScope(MemoryStack* stack, const char* name);
void mmStackEndScope(MemoryStack* stack);
