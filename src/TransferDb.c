#define MM_SCOPE_NAME "Transfer"

#include "TransferDb.h"
#include "Transfer.h"
#include "Json.h"
#include "Strings.h"

#include <string.h>

TransferDb tdbOpen(MemoryStack* scratch, Str8 path, b32 isFailedHistory)
{
    TransferDb db =
    {
        .file = sysOpenFile(scratch, path),
        .isFailedHistory = isFailedHistory,
    };
    return db;
}

b32 tdbClear(TransferDb* db)
{
    return sysTruncateFile(&db->file, 0);
}

b32 tdbAppend(TransferDb* db, MemoryStack* scratch, const TransferRow* row, uptr* offset)
{
    Str32 direction = row->direction == TransferDirection_Upload ? Str32Lit("upload") : Str32Lit("download");
    JsonField fields[7]; // NOTE: Four common fields and three for failures.
    uptr count = 0;
    fields[count++] = jsonMakeTextField("direction", direction);
    fields[count++] = jsonMakeTextField("remote", row->remotePath);
    fields[count++] = jsonMakeTextField("local", row->localPath);
    fields[count++] = jsonMakeNumberField("size", row->size);
    if (db->isFailedHistory)
    {
        Str32 state = row->state == TransferState_Canceled ? Str32Lit("canceled") : Str32Lit("failed");
        fields[count++] = jsonMakeTextField("state", state);
        fields[count++] = jsonMakeNumberField("bytesDone", row->bytesDone);
        fields[count++] = jsonMakeTextField("error", row->error);
    }

    *offset = db->file.size;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "history line");
    Str8 line = jsonWriteObjectLine(scratch, fields, count);
    b32 ok = line.size && sysAppendFile(&db->file, line);
    mmStackRewind(scratch, mark);
    return ok;
}

static b32 tdbParseLine(MemoryStack* scratch, Str8 line, b32 isFailed, TransferRow* row)
{
    JsonReader json =
    {
        .at = line.data,
        .end = line.data + line.size,
    };
    Str32 direction = {0};
    Str32 state = {0};
    i64 size = -1;
    i64 bytesDone = 0;
    b32 hasErrorField = 0;
    Str8 key;
    while (jsonNextMember(&json, &key))
    {
        if (jsonKeyIs(key, "direction"))
        {
            direction = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "remote"))
        {
            row->remotePath = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "local"))
        {
            row->localPath = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "size"))
        {
            size = jsonInteger(&json);
        }
        else if (isFailed && jsonKeyIs(key, "state"))
        {
            state = jsonString(scratch, &json);
        }
        else if (isFailed && jsonKeyIs(key, "bytesDone"))
        {
            bytesDone = jsonInteger(&json);
        }
        else if (isFailed && jsonKeyIs(key, "error"))
        {
            row->error = jsonString(scratch, &json);
            hasErrorField = 1;
        }
        else
        {
            jsonSkipValue(&json);
        }
    }
    jsonPeek(&json);
    if (json.failed || json.at != json.end || !row->remotePath.size || !row->localPath.size ||
        size < 0 || bytesDone < 0 || bytesDone > size)
    {
        return 0;
    }

    b32 isUpload = str32Equals(direction, Str32Lit("upload"));
    if (!isUpload && !str32Equals(direction, Str32Lit("download")))
    {
        return 0;
    }
    row->direction = isUpload ? TransferDirection_Upload : TransferDirection_Download;
    row->size = (uptr)size;
    row->bytesDone = isFailed ? (uptr)bytesDone : row->size;
    row->state = TransferState_Done;
    if (isFailed)
    {
        b32 isCanceled = str32Equals(state, Str32Lit("canceled"));
        if (!hasErrorField || (!isCanceled && !str32Equals(state, Str32Lit("failed"))))
        {
            return 0;
        }
        row->state = isCanceled ? TransferState_Canceled : TransferState_Failed;
    }
    return 1;
}

static b32 tdbFindWindow(SysFile* file, u32 lineCount, u8* chunk, uptr chunkSize, uptr* start)
{
    uptr end = file->size;
    u32 newlineCount = 0;
    while (end)
    {
        uptr size = end < chunkSize ? end : chunkSize;
        end -= size;
        if (!sysReadAt(*file, end, chunk, size))
        {
            return 0;
        }
        for (uptr i = size; i; i -= 1)
        {
            if (chunk[i - 1] != '\n')
            {
                continue;
            }
            uptr offset = end + i;
            if (!newlineCount && offset < file->size && !sysTruncateFile(file, offset))
            {
                return 0;
            }
            newlineCount += 1;
            if (newlineCount > lineCount)
            {
                *start = offset;
                return 1;
            }
        }
    }
    *start = 0;
    return newlineCount || !file->size || sysTruncateFile(file, 0);
}

b32 tdbGetWindow(TransferDb* db, MemoryStack* stack, u32 lineCount, uptr chunkSize, TransferDbWindow* window)
{
    Assert(chunkSize);
    MemoryStackMark mark = mmStackGetMarkNamed(stack, "history scan");
    u8* chunk = mmStackPush(stack, chunkSize);
    uptr start = 0;
    b32 ok = db->file.handle && chunk && tdbFindWindow(&db->file, lineCount, chunk, chunkSize, &start);
    mmStackRewind(stack, mark);
    if (!ok)
    {
        return 0;
    }

    window->offset = start;
    window->isFailedHistory = db->isFailedHistory;
    window->remaining.size = db->file.size - start;
    window->remaining.data = 0;
    if (!window->remaining.size)
    {
        return 1;
    }

    window->remaining.data = mmStackPush(stack, window->remaining.size);
    return window->remaining.data && sysReadAt(db->file, start, window->remaining.data, window->remaining.size);
}

b32 tdbReadRow(TransferDbWindow* window, MemoryStack* stack, TransferRow* row)
{
    Str8 line = window->remaining;
    u8* newline = memchr(line.data, '\n', line.size);
    if (!newline)
    {
        window->remaining.size = 0;
        return 0;
    }

    line.size = (uptr)(newline - line.data);
    window->remaining.data = newline + 1;
    window->remaining.size -= line.size + 1;
    window->offset += line.size + 1;

    TransferRow empty = {0};
    *row = empty;
    return tdbParseLine(stack, line, window->isFailedHistory, row);
}

#undef MM_SCOPE_NAME
