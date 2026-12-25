#define MM_SCOPE_NAME "Transfer"

#include "TransferDb.h"
#include "Utf8.h"

#include <string.h>

static b32 tdbOpenFile(SysFile* file, MemoryStack* scratch, Str8 path)
{
    *file = sysOpenFile(scratch, path);
    if (!file->handle)
    {
        return 0;
    }

    uptr tornSize = file->size % sizeof(TransferRecord);
    if (!tornSize)
    {
        return 1;
    }

    LogError("%.*s ends in a half-written record: cutting off its last %llu bytes", (int)path.size, (char*)path.data,
        (unsigned long long)tornSize);
    return sysTruncateFile(file, file->size - tornSize);
}

b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 pendingPath, Str8 donePath, Str8 failedPath)
{
    TransferDb empty = {0};
    *db = empty;
    return tdbOpenFile(&db->pending, scratch, pendingPath) && tdbOpenFile(&db->done, scratch, donePath) &&
        tdbOpenFile(&db->failed, scratch, failedPath);
}

static Str8 tdbGetRecordBytes(TransferRecord* record)
{
    Str8 bytes =
    {
        .data = (u8*)record,
        .size = sizeof(*record),
    };
    return bytes;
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

        ok = sysAppendFile(&db->pending, tdbGetRecordBytes(&record));
    }
    mmStackRewind(scratch, mark);
    return ok;
}

b32 tdbReadNextPending(TransferDb* db, TransferRecord* record)
{
    while (db->nextReadOffset < db->pending.size)
    {
        if (!sysReadAt(db->pending, db->nextReadOffset, record, sizeof(*record)))
        {
            db->hasReadError = 1;
            return 0;
        }
        record->pendingOffset = db->nextReadOffset;
        db->nextReadOffset += sizeof(*record);
        if (record->isFinished)
        {
            continue;
        }

        if (record->remotePathSize <= XFER_RECORD_TEXT_SIZE && record->localPathSize <= XFER_RECORD_TEXT_SIZE - record->remotePathSize)
        {
            return 1;
        }
        db->hasReadError = 1;
    }
    return 0;
}

// NOTE: Marked last: a crash in between runs the transfer again instead of losing it.
static void tdbFinishPending(TransferDb* db, SysFile* finishedFile, TransferRecord* record)
{
    record->isFinished = 1;
    Str8 bytes = tdbGetRecordBytes(record);
    if (!sysAppendFile(finishedFile, bytes) || !sysWriteAt(db->pending, record->pendingOffset, bytes))
    {
        db->hasWriteError = 1;
    }
}

void tdbAppendDone(TransferDb* db, TransferRecord* record)
{
    tdbFinishPending(db, &db->done, record);
}

void tdbAppendFailed(TransferDb* db, TransferRecord* record)
{
    tdbFinishPending(db, &db->failed, record);
}

#undef MM_SCOPE_NAME
