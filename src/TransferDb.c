#define MM_SCOPE_NAME "Transfer"

#include "TransferDb.h"
#include "Transfer.h"
#include "Json.h"
#include "Strings.h"

#include <string.h>

b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 pendingPath, Str8 donePath, Str8 failedPath)
{
    db->pending = sysOpenFile(scratch, pendingPath);
    if (!db->pending.handle)
    {
        return 0;
    }

    // NOTE: The app can still start with an unavailable history file.
    db->done = sysOpenFile(scratch, donePath);
    db->failed = sysOpenFile(scratch, failedPath);
    return 1;
}

b32 tdbClear(SysFile* file)
{
    return sysTruncateFile(file, 0);
}

static void tdbSetCommonFields(JsonField* fields, const TransferRow* row)
{
    Str32 direction = row->direction == TransferDirection_Upload ? Str32Lit("upload") : Str32Lit("download");
    fields[0] = jsonMakeTextField("direction", direction);
    fields[1] = jsonMakeTextField("remote", row->remotePath);
    fields[2] = jsonMakeTextField("local", row->localPath);
    fields[3] = jsonMakeNumberField("size", row->size);
}

static b32 tdbAppendLine(SysFile* file, MemoryStack* scratch, JsonField* fields, uptr count)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer line");
    Str8 line = jsonWriteObjectLine(scratch, fields, count);
    b32 ok = line.size && line.size <= TDB_MAX_LINE_SIZE && sysAppendFile(file, line);
    mmStackRewind(scratch, mark);
    return ok;
}

b32 tdbAppendPending(TransferDb* db, MemoryStack* scratch, const TransferRow* row, PendingMetadata metadata)
{
    JsonField fields[7];
    fields[0] = jsonMakeTextField("state", Str32Lit("PEND"));
    fields[1] = jsonMakeTextField("remoteName", metadata.remoteName);
    fields[2] = jsonMakeNumberField("mtime", metadata.modifiedTime);
    tdbSetCommonFields(fields + 3, row);

    // NOTE: Each successful add must survive a crash even halfway through a multi-file selection.
    return tdbAppendLine(&db->pending, scratch, fields, ArrayCount(fields)) && sysFlushFile(db->pending);
}

b32 tdbAppendDone(TransferDb* db, MemoryStack* scratch, const TransferRow* row)
{
    JsonField fields[4];
    tdbSetCommonFields(fields, row);
    return tdbAppendLine(&db->done, scratch, fields, ArrayCount(fields));
}

b32 tdbAppendFailed(TransferDb* db, MemoryStack* scratch, const TransferRow* row)
{
    if (row->error.size > TDB_MAX_LINE_SIZE)
    {
        return 0;
    }

    Str32 state = row->state == TransferState_Canceled ? Str32Lit("canceled") : Str32Lit("failed");
    JsonField fields[7];
    tdbSetCommonFields(fields, row);
    fields[4] = jsonMakeTextField("state", state);
    fields[5] = jsonMakeNumberField("bytesDone", row->bytesDone);
    fields[6] = jsonMakeTextField("error", row->error);
    return tdbAppendLine(&db->failed, scratch, fields, ArrayCount(fields));
}

typedef struct TransferFields
{
    Str32 remoteName;
    Str32 state;
    i64 modifiedTime;
    i64 bytesDone;
    b32 hasError;
} TransferFields;

static b32 tdbReadFields(TransferReader* reader, TransferRow* row, TransferFields* fields)
{
    MemoryStack* scratch = reader->stack;
    JsonReader json =
    {
        .at = reader->line.data,
        .end = reader->line.data + reader->line.size,
    };
    Str32 direction = {0};
    i64 size = -1;
    fields->modifiedTime = -1;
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
        else if (jsonKeyIs(key, "remoteName"))
        {
            fields->remoteName = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "mtime"))
        {
            fields->modifiedTime = jsonInteger(&json);
        }
        else if (jsonKeyIs(key, "state"))
        {
            fields->state = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "bytesDone"))
        {
            fields->bytesDone = jsonInteger(&json);
        }
        else if (jsonKeyIs(key, "error"))
        {
            row->error = jsonString(scratch, &json);
            fields->hasError = 1;
        }
        else
        {
            jsonSkipValue(&json);
        }
    }
    reader->failed = json.hasAllocationError;
    jsonPeek(&json);
    if (json.failed || json.at != json.end || !row->remotePath.size || !row->localPath.size || size < 0)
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
    return 1;
}

b32 tdbReadPending(TransferReader* reader, TransferRow* row, PendingMetadata* metadata)
{
    // NOTE: Only a fixed prefix can be updated in place by tdbSetState.
    Str8 prefix = Str8Lit("{\"state\":\"PEND\"");
    if (reader->line.size < prefix.size || memcmp(reader->line.data, prefix.data, prefix.size))
    {
        return 0;
    }

    TransferFields fields = {0};
    if (!tdbReadFields(reader, row, &fields) || !fields.remoteName.size ||
        (row->direction == TransferDirection_Upload && fields.modifiedTime < 0))
    {
        return 0;
    }

    metadata->remoteName = fields.remoteName;
    metadata->modifiedTime = row->direction == TransferDirection_Upload ? (u64)fields.modifiedTime : 0;
    row->state = TransferState_Queued;
    return 1;
}

b32 tdbReadDone(TransferReader* reader, TransferRow* row)
{
    TransferFields fields = {0};
    if (!tdbReadFields(reader, row, &fields))
    {
        return 0;
    }
    row->state = TransferState_Done;
    row->bytesDone = row->size;
    return 1;
}

b32 tdbReadFailed(TransferReader* reader, TransferRow* row)
{
    TransferFields fields = {0};
    if (!tdbReadFields(reader, row, &fields) || !fields.hasError ||
        fields.bytesDone < 0 || (uptr)fields.bytesDone > row->size)
    {
        return 0;
    }

    b32 isCanceled = str32Equals(fields.state, Str32Lit("canceled"));
    if (!isCanceled && !str32Equals(fields.state, Str32Lit("failed")))
    {
        return 0;
    }
    row->state = isCanceled ? TransferState_Canceled : TransferState_Failed;
    row->bytesDone = (uptr)fields.bytesDone;
    return 1;
}

b32 tdbTrimTornLine(SysFile* file, uptr completeSize)
{
    return sysTruncateFile(file, completeSize);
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

b32 tdbGetWindow(SysFile* file, MemoryStack* stack, u32 lineCount, uptr chunkSize, TransferDbWindow* window)
{
    Assert(chunkSize);
    MemoryStackMark mark = mmStackGetMarkNamed(stack, "history scan");
    u8* chunk = mmStackPush(stack, chunkSize);
    TransferDbWindow empty = {0};
    *window = empty;
    b32 ok = file->handle && chunk &&
        tdbFindWindow(*file, lineCount, chunk, chunkSize, TDB_MAX_WINDOW_SIZE, window);
    mmStackRewind(stack, mark);
    if (!ok)
    {
        return 0;
    }

    window->hasTornLine = window->completeSize < file->size;
    return 1;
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
    return sysWriteFileAt(db->pending, offset + 10, value) &&
        sysFlushFile(db->pending);
}

b32 tdbBeginRead(TransferReader* reader, MemoryStack* stack, SysFile file, uptr offset)
{
    TransferReader start =
    {
        .file = file,
        .stack = stack,
        .chunk = mmStackPush(stack, TDB_CHUNK_SIZE),
        .line =
        {
            .data = mmStackPush(stack, TDB_MAX_LINE_SIZE),
        },
        .at = offset,
        .completeSize = offset,
        .chunkStart = offset,
    };
    *reader = start;
    return start.chunk && start.line.data;
}

b32 tdbNextLine(TransferReader* reader)
{
    while (!reader->failed && reader->at < reader->file.size)
    {
        if (reader->at - reader->chunkStart == TDB_CHUNK_SIZE)
        {
            reader->chunkStart = reader->at;
        }
        uptr index = reader->at - reader->chunkStart;
        if (!index)
        {
            uptr left = reader->file.size - reader->at;
            uptr size = left < TDB_CHUNK_SIZE ? left : TDB_CHUNK_SIZE;
            if (!sysReadAt(reader->file, reader->at, reader->chunk, size))
            {
                reader->failed = 1;
                return 0;
            }
        }

        uptr length = reader->at - reader->completeSize;
        u8 byte = reader->chunk[index];
        reader->at += 1;
        if (byte == '\n')
        {
            reader->offset = reader->completeSize;
            reader->completeSize = reader->at;
            if (length < TDB_MAX_LINE_SIZE)
            {
                reader->line.size = length;
                return 1;
            }
        }
        else if (length < TDB_MAX_LINE_SIZE)
        {
            reader->line.data[length] = byte;
        }
    }
    return 0;
}

#undef MM_SCOPE_NAME
