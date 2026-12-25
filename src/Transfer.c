#include "Transfer.h"

TransferRecord* xferGetSlot(TransferManager* manager, u32 index)
{
    Assert(index < XFER_SLOT_COUNT);
    return &manager->slots[(manager->firstSlot + index) % XFER_SLOT_COUNT];
}

static void xferRetireFirst(TransferManager* manager, TransferDb* db)
{
    TransferRecord* record = xferGetSlot(manager, 0);
    manager->finishedCount += 1;
    if (manager->finishedCount % XFER_FAKE_FAILURE_INTERVAL == 0)
    {
        tdbAppendFailed(db, record);
    }
    else
    {
        tdbAppendDone(db, record);
    }
    manager->firstSlot = (manager->firstSlot + 1) % XFER_SLOT_COUNT;
    manager->usedSlotCount -= 1;
}

b32 xferUpdate(TransferManager* manager, TransferDb* db, f64 now)
{
    if (manager->usedSlotCount && now - manager->runStartTime >= XFER_FAKE_RUN_SECONDS)
    {
        xferRetireFirst(manager, db);
        manager->runStartTime = now;
    }

    if (!manager->usedSlotCount)
    {
        manager->runStartTime = now;
    }
    while (manager->usedSlotCount < XFER_SLOT_COUNT && tdbReadNextPending(db, xferGetSlot(manager, manager->usedSlotCount)))
    {
        manager->usedSlotCount += 1;
    }
    return manager->usedSlotCount != 0;
}

Str8 xferGetRemotePath(TransferRecord* record)
{
    Str8 path =
    {
        .data = record->text,
        .size = record->remotePathSize,
    };
    return path;
}

Str8 xferGetLocalPath(TransferRecord* record)
{
    Str8 path =
    {
        .data = record->text + record->remotePathSize,
        .size = record->localPathSize,
    };
    return path;
}
