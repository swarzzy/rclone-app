#pragma once

// Platform API: the few calls app code makes into the OS layer (Win32Platform.c).

#include "Base.h"

// Returns zeroed, read-write pages, or 0 when the OS is out of memory.
void* platformAllocPages(uptr size);
// Takes a pointer platformAllocPages returned.
void platformFreePages(void* memory);
