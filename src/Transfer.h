#pragma once

// Transfer manager: a circular buffer of slots. Pending transfers from TransferDb enter at its end, the first one runs,
// and once finished it leaves for TransferDb's done or failed file. Runs are fake for now: a delay, no copying.
//
//     tdbAppendPending(&db, scratch, TransferDirection_Download, remotePath, localPath, size);
//     b32 isActive = xferUpdate(&manager, &db, scratch, sysGetSeconds());   // every update
//     for (u32 i = 0; i < manager.usedSlotCount; i += 1) { ... xferGetSlot(&manager, i) ... }   // 0 is running

#include "TransferDb.h"

#define XFER_SLOT_COUNT 128
#define XFER_FAKE_RUN_SECONDS 2.0
#define XFER_FAKE_FAILURE_INTERVAL 4 // NOTE: Every fourth fake transfer fails.

typedef struct TransferManager
{
    TransferRecord slots[XFER_SLOT_COUNT];
    u32 firstSlot; // NOTE: The oldest transfer: the running one.
    u32 usedSlotCount;
    u32 finishedCount;
    f64 runStartTime; // NOTE: Seconds.
} TransferManager;

// now is from sysGetSeconds. Returns 1 while a transfer runs: keep updating.
b32 xferUpdate(TransferManager* manager, TransferDb* db, MemoryStack* scratch, f64 now);
// index counts from the running transfer.
TransferRecord* xferGetSlot(TransferManager* manager, u32 index);
Str8 xferGetRemotePath(const TransferRecord* record);
Str8 xferGetLocalPath(const TransferRecord* record);
