#include "Transfer.h"

// NOTE: index counts from the running transfer.
static TransferRecord* xferGetSlot(TransferManager* manager, u32 index)
{
    Assert(index < XFER_SLOT_COUNT);
    return &manager->slots[(manager->firstSlot + index) % XFER_SLOT_COUNT];
}

static void xferRetireFirst(TransferManager* manager, TransferDb* db, MemoryStack* scratch)
{
    TransferRecord* record = xferGetSlot(manager, 0);
    manager->finishedCount += 1;
    if (manager->finishedCount % XFER_FAKE_FAILURE_INTERVAL == 0)
    {
        tdbAppendFailed(db, scratch, record);
    }
    else
    {
        tdbAppendDone(db, scratch, record);
    }
    manager->firstSlot = (manager->firstSlot + 1) % XFER_SLOT_COUNT;
    manager->usedSlotCount -= 1;
}

b32 xferUpdate(TransferManager* manager, TransferDb* db, MemoryStack* scratch, f64 now)
{
    if (manager->usedSlotCount && now - manager->runStartTime >= XFER_FAKE_RUN_SECONDS)
    {
        xferRetireFirst(manager, db, scratch);
        manager->runStartTime = now;
    }

    if (!manager->usedSlotCount)
    {
        manager->runStartTime = now;
    }
    while (manager->usedSlotCount < XFER_SLOT_COUNT && tdbReadNextPending(db, scratch, xferGetSlot(manager, manager->usedSlotCount)))
    {
        manager->usedSlotCount += 1;
    }
    return manager->usedSlotCount != 0;
}

Str8 xferGetRemotePath(const TransferRecord* record)
{
    Str8 path =
    {
        .data = (u8*)record->text,
        .size = record->remotePathSize,
    };
    return path;
}

Str8 xferGetLocalPath(const TransferRecord* record)
{
    Str8 path =
    {
        .data = (u8*)record->text + record->remotePathSize,
        .size = record->localPathSize,
    };
    return path;
}
