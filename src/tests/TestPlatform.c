// Platform calls for the tests: real pages, with a count of live blocks and a switch that fakes running out of memory.

#include <windows.h>

static struct
{
    i32 liveBlocks;
    b32 outOfMemory;
} g_TestPlatform;

void* platformAllocPages(uptr size)
{
    if (g_TestPlatform.outOfMemory)
    {
        return 0;
    }
    void* memory = VirtualAlloc(0, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (memory)
    {
        g_TestPlatform.liveBlocks += 1;
    }
    return memory;
}

void platformFreePages(void* memory)
{
    g_TestPlatform.liveBlocks -= 1;
    VirtualFree(memory, 0, MEM_RELEASE);
}
