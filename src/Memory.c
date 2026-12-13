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
    MemoryStackMark mark = {0};
    mark.used = stack->used;
    mark.scopeCount = stack->scopeCount;
    return mark;
}

void mmStackRewind(MemoryStack* stack, MemoryStackMark mark)
{
    Assert(mark.used <= stack->used);
    if (mark.used <= stack->used)
    {
        stack->used = mark.used;
        if (stack->scopes)
        {
            while (stack->openScope)
            {
                MemoryScope* scope = &stack->scopes[stack->openScope - 1];
                if (scope->start < mark.used || (scope->start == mark.used && stack->openScope <= mark.scopeCount))
                {
                    break;
                }
                stack->openScope = scope->parent;
                stack->skippedScopeDepth += 1;
            }
            while (stack->scopeCount > stack->openScope && stack->scopes[stack->scopeCount - 1].start >= mark.used)
            {
                stack->scopeCount -= 1;
            }
            for (u32 i = 0; i < stack->scopeCount; i += 1)
            {
                if (stack->scopes[i].end > mark.used)
                {
                    stack->scopes[i].end = mark.used;
                }
            }
            for (u32 id = stack->openScope; id; id = stack->scopes[id - 1].parent)
            {
                stack->scopes[id - 1].end = mark.used;
            }
        }
    }
}

void mmStackBeginScope(MemoryStack* stack, const char* name)
{
    if (!stack->scopes)
    {
        return;
    }
    if (stack->skippedScopeDepth || stack->scopeCount == stack->scopeCapacity)
    {
        stack->skippedScopeDepth += 1;
        stack->scopesDropped += 1;
        return;
    }
    MemoryScope scope =
    {
        .name = name,
        .start = stack->used,
        .end = stack->used,
        .parent = stack->openScope,
    };
    stack->scopes[stack->scopeCount] = scope;
    stack->scopeCount += 1;
    stack->openScope = stack->scopeCount;
}

void mmStackEndScope(MemoryStack* stack)
{
    if (!stack->scopes)
    {
        return;
    }
    if (stack->skippedScopeDepth)
    {
        stack->skippedScopeDepth -= 1;
        return;
    }
    Assert(stack->openScope);
    if (stack->openScope)
    {
        MemoryScope* scope = &stack->scopes[stack->openScope - 1];
        scope->end = stack->used;
        if (scope->start == scope->end)
        {
            stack->scopeCount -= 1;
        }
        stack->openScope = scope->parent;
    }
}
