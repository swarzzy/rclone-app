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

static MemoryMarkHook* g_MemoryOnMark;
static MemoryRewindHook* g_MemoryOnRewind;

void mmSetScopeHooks(MemoryMarkHook* onMark, MemoryRewindHook* onRewind)
{
    g_MemoryOnMark = onMark;
    g_MemoryOnRewind = onRewind;
}

MemoryStackMark mmStackRecordMark(MemoryStack* stack, const char* subsystem, const char* name)
{
    MemoryStackMark mark = {0};
    mark.used = stack->used;
    if (g_MemoryOnMark)
    {
        g_MemoryOnMark(stack, subsystem, name, mark.used);
    }
    return mark;
}

void mmStackRewind(MemoryStack* stack, MemoryStackMark mark)
{
    Assert(mark.used <= stack->used);
    if (mark.used <= stack->used)
    {
        stack->used = mark.used;
        if (g_MemoryOnRewind)
        {
            g_MemoryOnRewind(stack, stack->used);
        }
    }
}
