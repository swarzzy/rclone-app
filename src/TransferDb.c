#define MM_SCOPE_NAME "Transfer"

#include "TransferDb.h"
#include "TransferJson.h"
#include "Utf8.h"

#include <string.h>

// NOTE: Cuts off a last line with no newline.
static b32 tdbTrimTornLine(SysFile* file, MemoryStack* scratch, Str8 path)
{
    uptr tailSize = file->size < TJSON_MAX_LINE_SIZE ? file->size : TJSON_MAX_LINE_SIZE;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer file tail");
    u8* tail = mmStackPush(scratch, TJSON_MAX_LINE_SIZE);
    b32 ok = tail && sysReadAt(*file, file->size - tailSize, tail, tailSize);
    uptr tornSize = 0;
    while (ok && tornSize < tailSize && tail[tailSize - tornSize - 1] != '\n')
    {
        tornSize += 1;
    }
    mmStackRewind(scratch, mark);

    // NOTE: No line is that long: the file isn't ours, so leave it alone.
    if (!ok || tornSize == TJSON_MAX_LINE_SIZE)
    {
        return 0;
    }
    if (!tornSize)
    {
        return 1;
    }
    LogError("%.*s ends in a half-written line: cutting off its last %llu bytes", (int)path.size, (char*)path.data,
        (unsigned long long)tornSize);
    return sysTruncateFile(file, file->size - tornSize);
}

static b32 tdbOpenFile(SysFile* file, MemoryStack* scratch, Str8 path)
{
    *file = sysOpenFile(scratch, path);
    return file->handle && (!file->size || tdbTrimTornLine(file, scratch, path));
}

b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 pendingPath, Str8 donePath, Str8 failedPath)
{
    TransferDb empty = {0};
    *db = empty;
    return tdbOpenFile(&db->pending, scratch, pendingPath) && tdbOpenFile(&db->done, scratch, donePath) &&
        tdbOpenFile(&db->failed, scratch, failedPath);
}

b32 tdbSetRecordPaths(TransferRecord* record, MemoryStack* scratch, Str32 remotePath, Str32 localPath)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer paths");
    Str8 remote = utf8FromStr32(scratch, remotePath);
    Str8 local = utf8FromStr32(scratch, localPath);
    b32 doPathsFit = remote.size && local.size && remote.size + local.size <= XFER_RECORD_TEXT_SIZE;
    if (doPathsFit)
    {
        record->remotePathSize = (u32)remote.size;
        record->localPathSize = (u32)local.size;
        memcpy(record->text, remote.data, remote.size);
        memcpy(record->text + remote.size, local.data, local.size);
    }
    mmStackRewind(scratch, mark);
    return doPathsFit;
}

static b32 tdbAppendLine(SysFile* file, MemoryStack* scratch, const TransferRecord* record)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer line");
    Str8 line = tjsonWriteLine(scratch, record);
    b32 ok = line.size && sysAppendFile(file, line);
    mmStackRewind(scratch, mark);
    return ok;
}

b32 tdbAppendPending(TransferDb* db, MemoryStack* scratch, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size)
{
    TransferRecord record =
    {
        .size = size,
        .direction = direction,
    };
    return tdbSetRecordPaths(&record, scratch, remotePath, localPath) && tdbAppendLine(&db->pending, scratch, &record);
}

// NOTE: The line at nextReadOffset, without its newline, on stack. Empty on a file error.
static Str8 tdbReadLine(TransferDb* db, MemoryStack* stack)
{
    Str8 line = {0};
    uptr remainingSize = db->pending.size - db->nextReadOffset;
    uptr readSize = remainingSize < TJSON_MAX_LINE_SIZE ? remainingSize : TJSON_MAX_LINE_SIZE;
    u8* data = mmStackPush(stack, readSize);
    if (!data || !sysReadAt(db->pending, db->nextReadOffset, data, readSize))
    {
        return line;
    }

    u8* newline = memchr(data, '\n', readSize);
    if (newline)
    {
        line.data = data;
        line.size = (uptr)(newline - data);
    }
    return line;
}

b32 tdbReadNextPending(TransferDb* db, MemoryStack* scratch, TransferRecord* record)
{
    b32 isFound = 0;
    while (!isFound && db->nextReadOffset < db->pending.size)
    {
        MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer line");
        Str8 line = tdbReadLine(db, scratch);
        b32 isValid = line.data && tjsonParseLine(scratch, line, record);
        mmStackRewind(scratch, mark);

        db->hasReadError |= !isValid;
        if (!line.data)
        {
            return 0;
        }
        record->pendingOffset = db->nextReadOffset;
        db->nextReadOffset += line.size + 1;
        isFound = isValid && !record->isFinished;
    }
    return isFound;
}

// NOTE: Marked last: a crash in between runs the transfer again instead of losing it.
static void tdbFinishPending(TransferDb* db, SysFile* finishedFile, MemoryStack* scratch, TransferRecord* record)
{
    record->isFinished = 1;
    if (!tdbAppendLine(finishedFile, scratch, record) ||
        !sysWriteAt(db->pending, record->pendingOffset + TJSON_FINISHED_OFFSET, Str8Lit("1")))
    {
        db->hasWriteError = 1;
    }
}

void tdbAppendDone(TransferDb* db, MemoryStack* scratch, TransferRecord* record)
{
    tdbFinishPending(db, &db->done, scratch, record);
}

void tdbAppendFailed(TransferDb* db, MemoryStack* scratch, TransferRecord* record)
{
    tdbFinishPending(db, &db->failed, scratch, record);
}

#undef MM_SCOPE_NAME
