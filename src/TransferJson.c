#define MM_SCOPE_NAME "Transfer"

#include "TransferJson.h"
#include "Json.h"
#include "Strings.h"
#include "Transfer.h"
#include "Utf8.h"

Str8 tjsonWriteLine(MemoryStack* stack, const TransferRecord* record)
{
    Str32 direction = record->direction == TransferDirection_Upload ? Str32Lit("upload") : Str32Lit("download");
    Str32 remotePath = utf8ToStr32(stack, xferGetRemotePath(record));
    Str32 localPath = utf8ToStr32(stack, xferGetLocalPath(record));
    Str8 noLine = {0};
    if (!remotePath.size || !localPath.size)
    {
        return noLine;
    }

    JsonField fields[] =
    {
        jsonMakeNumberField("isFinished", record->isFinished != 0),
        jsonMakeTextField("direction", direction),
        jsonMakeTextField("remote", remotePath),
        jsonMakeTextField("local", localPath),
        jsonMakeNumberField("size", record->size),
    };
    return jsonWriteObjectLine(stack, fields, ArrayCount(fields));
}

b32 tjsonParseLine(MemoryStack* scratch, Str8 line, TransferRecord* record)
{
    JsonReader json =
    {
        .at = line.data,
        .end = line.data + line.size,
    };
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer line");
    Str32 direction = {0};
    Str32 remotePath = {0};
    Str32 localPath = {0};
    i64 isFinished = -1;
    i64 size = -1;
    Str8 key;
    while (jsonNextMember(&json, &key))
    {
        if (jsonKeyIs(key, "isFinished"))
        {
            isFinished = jsonInteger(&json);
        }
        else if (jsonKeyIs(key, "direction"))
        {
            direction = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "remote"))
        {
            remotePath = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "local"))
        {
            localPath = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "size"))
        {
            size = jsonInteger(&json);
        }
        else
        {
            jsonSkipValue(&json);
        }
    }
    jsonPeek(&json);

    b32 isUpload = str32Equals(direction, Str32Lit("upload"));
    b32 isDownload = str32Equals(direction, Str32Lit("download"));
    b32 ok = !json.failed && json.at == json.end && isFinished >= 0 && size >= 0 && (isUpload || isDownload);
    if (ok)
    {
        record->isFinished = isFinished != 0;
        record->direction = isUpload ? TransferDirection_Upload : TransferDirection_Download;
        record->size = (uptr)size;
        ok = tdbSetRecordPaths(record, scratch, remotePath, localPath);
    }
    mmStackRewind(scratch, mark);
    return ok;
}

#undef MM_SCOPE_NAME
