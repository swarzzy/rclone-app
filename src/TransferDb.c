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
    // NOTE: Do not create a line that would cause the next startup to discard the file.
    if (row->error.size > TDB_MAX_LINE_SIZE)
    {
        return 0;
    }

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
    b32 ok = line.size && line.size <= TDB_MAX_LINE_SIZE && sysAppendFile(&db->file, line);
    mmStackRewind(scratch, mark);
    return ok;
}

static b32 tdbParseLine(MemoryStack* scratch, Str8 line, TransferDbWindow* window, TransferRow* row)
{
    JsonReader json =
    {
        .at = line.data,
        .end = line.data + line.size,
    };
    b32 isFailed = window->isFailedHistory;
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
    window->hasAllocationError = json.hasAllocationError;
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

b32 tdbTrimTornLine(TransferDb* db, uptr completeSize)
{
    return sysTruncateFile(&db->file, completeSize);
}

static b32 tdbFindWindow(SysFile file, u32 lineCount, u8* chunk, uptr chunkSize, uptr maxWindowSize, TransferDbWindow* window)
{
    uptr end = file.size;
    uptr lineEnd = file.size;
    u32 newlineCount = 0;
    while (end)
    {
        uptr size = end < chunkSize ? end : chunkSize;
        end -= size;
        if (!sysReadAt(file, end, chunk, size))
        {
            return 0;
        }
        for (uptr i = size; i; i -= 1)
        {
            uptr offset = end + i;
            if (chunk[i - 1] == '\n')
            {
                if (!newlineCount)
                {
                    window->completeSize = offset;
                }
                lineEnd = offset;
                newlineCount += 1;
                if (newlineCount > lineCount)
                {
                    window->offset = offset;
                    return 1;
                }
            }

            // NOTE: Count the newline with its line. Bound an unterminated suffix too.
            uptr start = offset - 1;
            if (lineEnd - start > TDB_MAX_LINE_SIZE ||
                (newlineCount && window->completeSize - start > maxWindowSize))
            {
                window->exceedsLimit = 1;
                return 0;
            }
        }
    }
    return 1;
}

b32 tdbGetWindow(TransferDb* db, MemoryStack* stack, u32 lineCount, uptr chunkSize, TransferDbWindow* window)
{
    Assert(chunkSize);
    MemoryStackMark mark = mmStackGetMarkNamed(stack, "history scan");
    u8* chunk = mmStackPush(stack, chunkSize);
    TransferDbWindow empty = {0};
    *window = empty;
    b32 ok = db->file.handle && chunk &&
        tdbFindWindow(db->file, lineCount, chunk, chunkSize, TDB_MAX_WINDOW_SIZE, window);
    mmStackRewind(stack, mark);
    if (!ok)
    {
        return 0;
    }

    window->hasTornLine = window->completeSize < db->file.size;
    window->isFailedHistory = db->isFailedHistory;
    window->remaining.size = window->completeSize - window->offset;
    if (!window->remaining.size)
    {
        return 1;
    }

    window->remaining.data = mmStackPush(stack, window->remaining.size);
    return window->remaining.data && sysReadAt(db->file, window->offset, window->remaining.data, window->remaining.size);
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
    return tdbParseLine(stack, line, window, row);
}

#undef MM_SCOPE_NAME
