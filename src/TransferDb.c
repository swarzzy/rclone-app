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

b32 tdbAppend(TransferDb* db, MemoryStack* scratch, const TransferRow* row, const PendingSource* source, uptr* offset)
{
    // NOTE: Do not create a line that would cause the next startup to discard the file.
    if (row->error.size > TDB_MAX_LINE_SIZE)
    {
        return 0;
    }

    Str32 direction = row->direction == TransferDirection_Upload ? Str32Lit("upload") : Str32Lit("download");
    JsonField fields[7]; // NOTE: Four common fields and three for pending or failed transfers.
    uptr count = 0;
    if (source)
    {
        fields[count++] = jsonMakeTextField("state", Str32Lit("PEND"));
        fields[count++] = jsonMakeTextField("remoteName", source->remoteName);
        fields[count++] = jsonMakeNumberField("mtime", source->modifiedTime);
    }
    fields[count++] = jsonMakeTextField("direction", direction);
    fields[count++] = jsonMakeTextField("remote", row->remotePath);
    fields[count++] = jsonMakeTextField("local", row->localPath);
    fields[count++] = jsonMakeNumberField("size", row->size);
    if (!source && db->isFailedHistory)
    {
        Str32 state = row->state == TransferState_Canceled ? Str32Lit("canceled") : Str32Lit("failed");
        fields[count++] = jsonMakeTextField("state", state);
        fields[count++] = jsonMakeNumberField("bytesDone", row->bytesDone);
        fields[count++] = jsonMakeTextField("error", row->error);
    }

    *offset = db->file.size;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer line");
    Str8 line = jsonWriteObjectLine(scratch, fields, count);
    b32 ok = line.size && line.size <= TDB_MAX_LINE_SIZE && sysAppendFile(&db->file, line);
    if (source && ok)
    {
        ok = sysFlushFile(db->file);
    }
    mmStackRewind(scratch, mark);
    return ok;
}

static b32 tdbParseLine(MemoryStack* scratch, Str8 line, TransferDbWindow* window, TransferRow* row, PendingSource* source)
{
    JsonReader json =
    {
        .at = line.data,
        .end = line.data + line.size,
    };
    b32 isFailed = window->isFailedHistory;
    Str32 direction = {0};
    Str32 state = {0};
    i64 modifiedTime = -1;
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
        else if (source && jsonKeyIs(key, "remoteName"))
        {
            source->remoteName = jsonString(scratch, &json);
        }
        else if (source && jsonKeyIs(key, "mtime"))
        {
            modifiedTime = jsonInteger(&json);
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
    if (source)
    {
        if (!source->remoteName.size || (isUpload && modifiedTime < 0))
        {
            return 0;
        }
        source->modifiedTime = isUpload ? (u64)modifiedTime : 0;
        row->state = TransferState_Queued;
        row->bytesDone = 0;
    }
    else if (isFailed)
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
    return tdbParseLine(stack, line, window, row, 0);
}

b32 tdbSetState(TransferDb* db, uptr offset, const TransferRow* row)
{
    Str8 value = Str8Lit("FAIL");
    if (row->state == TransferState_Done)
    {
        value = Str8Lit("DONE");
    }
    else if (row->state == TransferState_Canceled)
    {
        value = Str8Lit("CANC");
    }
    // NOTE: The writer always puts {"state":" first.
    return sysWriteAt(db->file, offset + 10, value) && sysFlushFile(db->file);
}

#define TDB_CHUNK_SIZE Kilobytes(64)

b32 tdbBeginPending(PendingReader* reader, MemoryStack* stack)
{
    reader->chunk = mmStackPush(stack, TDB_CHUNK_SIZE);
    reader->line = mmStackPush(stack, TDB_MAX_LINE_SIZE);
    reader->at = 0;
    reader->completeSize = 0;
    return reader->chunk && reader->line;
}

b32 tdbReadPending(TransferDb* db, PendingReader* reader, MemoryStack* stack, TransferRow* row, PendingSource* source, uptr* offset)
{
    PendingSource empty = {0};
    *source = empty;
    Str8 prefix = Str8Lit("{\"state\":\"PEND\"");
    while (reader->at < db->file.size)
    {
        uptr index = reader->at % TDB_CHUNK_SIZE;
        if (!index)
        {
            uptr left = db->file.size - reader->at;
            uptr size = left < TDB_CHUNK_SIZE ? left : TDB_CHUNK_SIZE;
            if (!sysReadAt(db->file, reader->at, reader->chunk, size))
            {
                return 0;
            }
        }

        uptr length = reader->at - reader->completeSize;
        u8 byte = reader->chunk[index];
        reader->at += 1;
        if (byte != '\n')
        {
            if (length < TDB_MAX_LINE_SIZE)
            {
                reader->line[length] = byte;
            }
            continue;
        }

        *offset = reader->completeSize;
        reader->completeSize = reader->at;
        if (length >= TDB_MAX_LINE_SIZE || length < prefix.size || memcmp(reader->line, prefix.data, prefix.size))
        {
            continue;
        }

        Str8 line =
        {
            .data = reader->line,
            .size = length,
        };
        TransferDbWindow window = {0};
        TransferRow entry = {0};
        PendingSource pending = {0};
        if (tdbParseLine(stack, line, &window, &entry, &pending))
        {
            *row = entry;
            *source = pending;
        }
        return !window.hasAllocationError;
    }
    return 1;
}

#undef MM_SCOPE_NAME
