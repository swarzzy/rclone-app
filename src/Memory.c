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

MemoryStackMark mmStackGetMark(MemoryStack* stack)
{
    MemoryStackMark mark = {.used = stack->used};
    return mark;
}

void mmStackRewind(MemoryStack* stack, MemoryStackMark mark)
{
    Assert(mark.used <= stack->used);
    if (mark.used > stack->used)
    {
        return;
    }
    stack->used = mark.used;
    u32 count = 0;
    for (u32 i = 0; i < stack->scopeCount; i += 1)
    {
        MemoryScope scope = stack->scopes[i];
        if (scope.start < mark.used)
        {
            scope.end = scope.end > mark.used ? mark.used : scope.end;
            stack->scopes[count++] = scope;
        }
    }
    stack->scopeCount = count;
    for (u32 i = 0; i < stack->scopeDepth && i < ArrayCount(stack->openScopes); i += 1)
    {
        if (stack->openScopes[i].start > mark.used)
        {
            stack->openScopes[i].start = mark.used;
        }
    }
}

void mmStackBeginScope(MemoryStack* stack, const char* name)
{
    if (!stack->scopes)
    {
        return;
    }
    u32 index = stack->scopeDepth++;
    if (index < ArrayCount(stack->openScopes))
    {
        MemoryOpenScope scope =
        {
            .name = name,
            .start = stack->used,
        };
        stack->openScopes[index] = scope;
    }
    else
    {
        stack->scopesDropped += 1;
    }
}

void mmStackEndScope(MemoryStack* stack)
{
    if (!stack->scopes)
    {
        return;
    }
    Assert(stack->scopeDepth);
    if (!stack->scopeDepth)
    {
        return;
    }
    u32 index = --stack->scopeDepth;
    if (index >= ArrayCount(stack->openScopes))
    {
        return;
    }
    MemoryOpenScope open = stack->openScopes[index];
    if (stack->used <= open.start)
    {
        return;
    }
    if (stack->scopeCount == stack->scopeCapacity)
    {
        stack->scopesDropped += 1;
        return;
    }
    MemoryScope scope =
    {
        .name = open.name,
        .start = open.start,
        .end = stack->used,
    };
    stack->scopes[stack->scopeCount++] = scope;
}
