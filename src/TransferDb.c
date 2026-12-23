#define MM_SCOPE_NAME "Transfer"

#include "TransferDb.h"
#include "Transfer.h"
#include "Json.h"
#include "Strings.h"
#include "Utf8.h"

#include <string.h>

b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 directory, b32 isScript)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    Str8 pending = isScript ? Str8Lit("pending-test.jsonl") : Str8Lit("pending.jsonl");
    Str8 done = isScript ? Str8Lit("done-test.jsonl") : Str8Lit("done.jsonl");
    Str8 failed = isScript ? Str8Lit("failed-test.jsonl") : Str8Lit("failed.jsonl");
    db->pending = sysOpenFile(scratch, str8Concat(scratch, directory, pending));
    if (db->pending.handle)
    {
        // NOTE: The app can still start with an unavailable history file.
        db->done = sysOpenFile(scratch, str8Concat(scratch, directory, done));
        db->failed = sysOpenFile(scratch, str8Concat(scratch, directory, failed));
    }
    mmStackRewind(scratch, mark);
    return db->pending.handle != 0;
}

static void tdbSetCommonFields(JsonField* fields, const TransferRow* row)
{
    Str32 direction = row->direction == TransferDirection_Upload ? Str32Lit("upload") : Str32Lit("download");
    fields[0] = jsonMakeTextField("direction", direction);
    fields[1] = jsonMakeTextField("remote", row->remotePath);
    fields[2] = jsonMakeTextField("local", row->localPath);
    fields[3] = jsonMakeNumberField("size", row->size);
}

static TransferDbId tdbAppendLine(SysFile* file, MemoryStack* scratch, JsonField* fields, uptr count, b32 flush)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer line");
    Str8 line = jsonWriteObjectLine(scratch, fields, count);
    TransferDbId id = jslAppend(file, line, flush);
    mmStackRewind(scratch, mark);
    return id;
}

TransferDbId tdbAppendPending(TransferDb* db, MemoryStack* scratch, const TransferRow* row, PendingMetadata metadata)
{
    JsonField fields[7];
    fields[0] = jsonMakeTextField("state", Str32Lit("PEND"));
    fields[1] = jsonMakeTextField("remoteName", metadata.remoteName);
    fields[2] = jsonMakeNumberField("mtime", metadata.modifiedTime);
    tdbSetCommonFields(fields + 3, row);

    // NOTE: Each successful add must survive a crash even halfway through a multi-file selection.
    return tdbAppendLine(&db->pending, scratch, fields, ArrayCount(fields), 1);
}

TransferDbId tdbAppendDone(TransferDb* db, MemoryStack* scratch, const TransferRow* row)
{
    JsonField fields[4];
    tdbSetCommonFields(fields, row);
    return tdbAppendLine(&db->done, scratch, fields, ArrayCount(fields), 0);
}

TransferDbId tdbAppendFailed(TransferDb* db, MemoryStack* scratch, const TransferRow* row)
{
    if (row->error.size > JSL_MAX_LINE_SIZE)
    {
        TransferDbId invalid = {0};
        return invalid;
    }

    Str32 state = row->state == TransferState_Canceled ? Str32Lit("canceled") : Str32Lit("failed");
    JsonField fields[7];
    tdbSetCommonFields(fields, row);
    fields[4] = jsonMakeTextField("state", state);
    fields[5] = jsonMakeNumberField("bytesDone", row->bytesDone);
    fields[6] = jsonMakeTextField("error", row->error);
    return tdbAppendLine(&db->failed, scratch, fields, ArrayCount(fields), 0);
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
    if (!xferDoPathsFit(row->remotePath, row->localPath))
    {
        LogError("Skipped a queued transfer, its paths are too long: %s", utf8Text(row->remotePath).data);
        return 0;
    }

    metadata->remoteName = fields.remoteName;
    metadata->modifiedTime = row->direction == TransferDirection_Upload ? (u64)fields.modifiedTime : 0;
    row->dbId = reader->id;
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

b32 tdbSetState(TransferDb* db, TransferDbId id, TransferState state)
{
    Str8 value;
    if (state == TransferState_Done)
    {
        value = Str8Lit("DONE");
    }
    else if (state == TransferState_Failed)
    {
        value = Str8Lit("FAIL");
    }
    else if (state == TransferState_Canceled)
    {
        value = Str8Lit("CANC");
    }
    else
    {
        return 0;
    }

    return jslReplaceAfterPrefix(&db->pending, id, Str8Lit("{\"state\":\""), value);
}

b32 tdbBeginPendingRead(TransferDb* db, TransferReader* reader, MemoryStack* stack)
{
    return jslBeginRead(reader, stack, &db->pending, 0, 0);
}

b32 tdbBeginDoneRead(TransferDb* db, TransferReader* reader, MemoryStack* stack, u32 count, uptr chunkSize)
{
    return jslBeginRead(reader, stack, &db->done, count, chunkSize);
}

b32 tdbBeginFailedRead(TransferDb* db, TransferReader* reader, MemoryStack* stack, u32 count, uptr chunkSize)
{
    return jslBeginRead(reader, stack, &db->failed, count, chunkSize);
}

b32 tdbNextLine(TransferReader* reader)
{
    return jslNextLine(reader);
}

b32 tdbEndRead(TransferReader* reader)
{
    return jslTrimTornLine(reader);
}

b32 tdbEndPendingRead(TransferReader* reader, b32 hasPending)
{
    if (reader->failed)
    {
        return 0;
    }
    return hasPending ? tdbEndRead(reader) : jslClear(reader->file);
}

b32 tdbReadNextPending(TransferDb* db, MemoryStack* scratch, TransferDbId* cursor, TransferRow* row)
{
    TransferReader reader = {0};
    if (!jslBeginAt(&reader, scratch, &db->pending, *cursor))
    {
        return 0;
    }
    while (jslNextLine(&reader))
    {
        MemoryStackMark mark = mmStackGetMarkNamed(scratch, "pending text");
        TransferRow entry = {0};
        PendingMetadata metadata;
        if (tdbReadPending(&reader, &entry, &metadata))
        {
            *cursor = jslNextId(&reader);
            *row = entry;
            return 1;
        }
        mmStackRewind(scratch, mark);
    }
    return 0;
}

b32 tdbClearDone(TransferDb* db)
{
    return jslClear(&db->done);
}

b32 tdbClearFailed(TransferDb* db)
{
    return jslClear(&db->failed);
}

#undef MM_SCOPE_NAME
