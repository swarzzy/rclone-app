#pragma once

// Transfer manager: a fixed set of slots, filled in file order from the pending transfers in TransferDb. Nothing runs
// them yet, so a filled slot stays filled.
//
//     tdbAppendPending(&db, scratch, TransferDirection_Download, remotePath, localPath, size);
//     xferUpdate(&manager, &db);   // every update: free slots take the next pending records
//     for each slot in manager.slots with isUsed: draw it

#include "TransferDb.h"

#define XFER_SLOT_COUNT 128

typedef struct TransferManager
{
    TransferRecord slots[XFER_SLOT_COUNT];
    u32 nextTransferId;
} TransferManager;

void xferUpdate(TransferManager* manager, TransferDb* db);
Str8 xferGetRemotePath(TransferRecord* record);
Str8 xferGetLocalPath(TransferRecord* record);
