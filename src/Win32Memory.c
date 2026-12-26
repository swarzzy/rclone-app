// Included by Win32Platform.c and the command-line tools.

void* sysReservePages(uptr size)
{
    return VirtualAlloc(0, size, MEM_RESERVE, PAGE_NOACCESS);
}

b32 sysCommitPages(void* memory, uptr size)
{
    return VirtualAlloc(memory, size, MEM_COMMIT, PAGE_READWRITE) != 0;
}

void sysDecommitPages(void* memory, uptr size)
{
    VirtualFree(memory, size, MEM_DECOMMIT);
}

void sysFreePages(void* memory)
{
    VirtualFree(memory, 0, MEM_RELEASE);
}
