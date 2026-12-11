#include "Base.h"
#include "Platform.h"

#include <windows.h>
#include <stdio.h>

void* platformAllocPages(uptr size)
{
    return VirtualAlloc(0, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

void platformFreePages(void* memory)
{
    VirtualFree(memory, 0, MEM_RELEASE);
}

int wmain(void)
{
    printf("Hello, world! rclone-app %s\n", APP_VERSION);
    return 0;
}
