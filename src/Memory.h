#pragma once

// Stack allocator: a bump allocator over one fixed-size block. mmStackReserve takes the block as
// reserved address space and commits pages as pushes reach them, so a stack can reserve far more
// than it will use. mmStackCreate takes a buffer the caller owns, all usable from the start.
//
//     #define MM_SCOPE_NAME "Example"
//     MemoryStack stack = mmStackReserve(Gigabytes(1));
//     MemoryStackMark mark = mmStackGetMark(&stack);
//     u8* text = mmStackPush(&stack, 256);
//     mmStackRewind(&stack, mark);
//
// Scratch memory is a mark and a rewind on a stack that outlives the work, usually the frame stack.
// Rewind keeps pages committed. Pushed memory is not zeroed. A zeroed MemoryStack has no memory, so
// every push fails.
//
// A mark also starts a scope, with a subsystem and optional name: the bytes pushed after it belong to it until the
// next mark or a rewind past it. The stack keeps no record of that; mmSetScopeHooks lets the platform hand marks and
// rewinds to the debug overlay, which draws them.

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
// NOTE: The mark macros require a file-local MM_SCOPE_NAME.
MemoryStackMark mmStackRecordMark(MemoryStack* stack, const char* subsystem, const char* name);
#define mmStackGetMark(stack) mmStackRecordMark((stack), MM_SCOPE_NAME, 0)
#define mmStackGetMarkNamed(stack, name) mmStackRecordMark((stack), MM_SCOPE_NAME, (name))

// A mark already rewound past is a programmer error caught only by Assert.
void mmStackRewind(MemoryStack* stack, MemoryStackMark mark);

// NOTE: Called on every mark and rewind of any stack. used is the stack's used bytes
// after the call. 0 for both (the default) calls nothing.
typedef void MemoryMarkHook(const MemoryStack* stack, const char* subsystem, const char* name, uptr used);
typedef void MemoryRewindHook(const MemoryStack* stack, uptr used);
void mmSetScopeHooks(MemoryMarkHook* onMark, MemoryRewindHook* onRewind);
