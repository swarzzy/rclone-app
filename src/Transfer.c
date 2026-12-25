#include "Transfer.h"

void xferUpdate(TransferManager* manager, TransferDb* db)
{
    for (u32 i = 0; i < XFER_SLOT_COUNT; i += 1)
    {
        TransferRecord* slot = &manager->slots[i];
        if (slot->isUsed)
        {
            continue;
        }

        TransferRecord record;
        if (!tdbReadNextPending(db, &record))
        {
            return;
        }
        record.isUsed = 1;
        record.transferId = manager->nextTransferId;
        manager->nextTransferId += 1;
        *slot = record;
    }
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
