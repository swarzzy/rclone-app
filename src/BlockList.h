#pragma once

// Single-threaded list of fixed-stride slots. The allocator outlives the list and supplies
// both address and data blocks. Growth keeps existing addresses stable and leaves slots uninitialized.
// On allocation failure append and insert return 0. All growth leaves count unchanged on failure.
// Clear keeps storage. Release returns unused blocks, so clear then release to free everything.

#include "Memory.h"

#ifndef BL_TOP_COUNT
#define BL_TOP_COUNT 16
#endif

typedef struct BlockList
{
    BlockAllocator* blocks;
    u8** top[BL_TOP_COUNT];
    u64 count;
    u64 dataBlockCount;
    uptr stride;
    u32 dataShift;
    u32 addressShift;
    u64 dataMask;
    u64 addressMask;
} BlockList;

BlockList blCreate(BlockAllocator* blocks, uptr elementSize, uptr elementAlignment);
void* blAppend(BlockList* list);
void* blGet(BlockList* list, u64 index);
void* blInsertShift(BlockList* list, u64 index);
void blRemoveShift(BlockList* list, u64 index);
void blRemoveFlip(BlockList* list, u64 index);
void blAddMany(BlockList* list, u64 count);
void blClear(BlockList* list);
void blRelease(BlockList* list);
