#define MM_SCOPE_NAME "Transfer"

#include "TransferDb.h"
#include "Utf8.h"

#include <string.h>

b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 path)
{
    TransferDb opened =
    {
        .file = sysOpenFile(scratch, path),
    };
    *db = opened;
    if (!db->file.handle)
    {
        return 0;
    }

    uptr tornSize = db->file.size % sizeof(TransferRecord);
    if (!tornSize)
    {
        return 1;
    }

    LogError("the pending transfers file ends in a half-written record: cutting off its last %llu bytes", (unsigned long long)tornSize);
    return sysTruncateFile(&db->file, db->file.size - tornSize);
}

b32 tdbAppendPending(TransferDb* db, MemoryStack* scratch, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer paths");
    Str8 remote = utf8FromStr32(scratch, remotePath);
    Str8 local = utf8FromStr32(scratch, localPath);
    b32 ok = 0;
    if (remote.size && local.size && remote.size + local.size <= XFER_RECORD_TEXT_SIZE)
    {
        TransferRecord record =
        {
            .size = size,
            .direction = direction,
            .remotePathSize = (u32)remote.size,
            .localPathSize = (u32)local.size,
        };
        memcpy(record.text, remote.data, remote.size);
        memcpy(record.text + remote.size, local.data, local.size);

        Str8 bytes =
        {
            .data = (u8*)&record,
            .size = sizeof(record),
        };
        ok = sysAppendFile(&db->file, bytes);
    }
    mmStackRewind(scratch, mark);
    return ok;
}

b32 tdbReadNextPending(TransferDb* db, TransferRecord* record)
{
    while (db->nextReadOffset < db->file.size)
    {
        if (!sysReadAt(db->file, db->nextReadOffset, record, sizeof(*record)))
        {
            db->hasReadError = 1;
            return 0;
        }
        db->nextReadOffset += sizeof(*record);

        if (record->remotePathSize <= XFER_RECORD_TEXT_SIZE && record->localPathSize <= XFER_RECORD_TEXT_SIZE - record->remotePathSize)
        {
            return 1;
        }
        db->hasReadError = 1;
    }
    return 0;
}

#undef MM_SCOPE_NAME
