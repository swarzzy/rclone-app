// Three files of JSON lines: pending, done and failed. A finished transfer is appended to done or failed, then marked
// finished in pending. A canceled one is only marked. Retrying a failed one appends it to pending again and sets its
// isFinished in failed to 0. A record's id is the offset of its line in the file it was read from.
//
//     {"isFinished":0,"direction":"upload","existing":"overwrite","remoteName":"Home","remote":"bucket/a.txt",
//      "local":"C:\\a.txt","size":5,"s3Size":4,"s3UploadTime":1765000000,
//      "localModifiedTime":17650000001234567,"error":""}
//
// s3Size and s3UploadTime are the version an upload may replace, 0 for no file. size and localModifiedTime are the local
// file an upload may send; localModifiedTime is 0 when it was missing, and then it isn't checked.

#define MM_SCOPE_NAME "Transfer"

#include "Json.h"
#include "Strings.h"
#include "TransferDb.h"
#include "Utf8.h"

#include <string.h>

// NOTE: Texts that fit a TransferRecord take at most JSON_ESCAPED_MAX times their size, and the rest is short.
#define TDB_MAX_LINE_SIZE Kilobytes(32) // NOTE: Includes the newline.
#define TDB_LATEST_READ_SIZE Kilobytes(256) // NOTE: How much of a file's end tdbReadLatest looks at.
// NOTE: isFinished comes first and is one digit, so it can be changed in place.
#define TDB_FINISHED_OFFSET (sizeof("{\"isFinished\":") - 1)

typedef enum TransferField
{
    TransferField_IsFinished,
    TransferField_Direction,
    TransferField_Existing,
    TransferField_RemoteName,
    TransferField_Remote,
    TransferField_Local,
    TransferField_Size,
    TransferField_S3Size,
    TransferField_S3UploadTime,
    TransferField_LocalModifiedTime,
    TransferField_Error,
    TransferField_Count
} TransferField;

// NOTE: What the files call each RemoteExisting.
static Str32 tdbGetExistingName(RemoteExisting existing)
{
    const Str32 names[RemoteExisting_Count] =
    {
        [RemoteExisting_Overwrite] = Str32Lit("overwrite"),
        [RemoteExisting_Skip] = Str32Lit("skip"),
        [RemoteExisting_Fail] = Str32Lit("fail"),
    };
    return names[existing];
}

// NOTE: Cuts off a last line with no newline.
static b32 tdbTrimTornLine(SysFile* file, MemoryStack* scratch, Str8 path)
{
    uptr tailSize = file->size < TDB_MAX_LINE_SIZE ? file->size : TDB_MAX_LINE_SIZE;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer file tail");
    u8* tail = mmStackPush(scratch, TDB_MAX_LINE_SIZE);
    b32 wasTailRead = tail && sysReadAt(*file, file->size - tailSize, tail, tailSize);

    uptr tornSize = 0;
    while (wasTailRead && tornSize < tailSize && tail[tailSize - tornSize - 1] != '\n')
    {
        tornSize += 1;
    }
    mmStackRewind(scratch, mark);

    // NOTE: No line is that long: the file isn't ours, so leave it alone.
    if (!wasTailRead || tornSize == TDB_MAX_LINE_SIZE)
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
    b32 isUsable = file->handle != 0;
    if (isUsable && file->size)
    {
        isUsable = tdbTrimTornLine(file, scratch, path);
    }
    if (isUsable)
    {
        return 1;
    }

    // NOTE: Closed, so nothing is written to a file that isn't ours.
    sysCloseFile(file);
    LogError("couldn't open %.*s", (int)path.size, (char*)path.data);
    return 0;
}

b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 pendingPath, Str8 donePath, Str8 failedPath)
{
    TransferDb empty = {0};
    *db = empty;

    b32 isPendingOpen = tdbOpenFile(&db->pending, scratch, pendingPath);
    b32 isDoneOpen = tdbOpenFile(&db->done, scratch, donePath);
    b32 isFailedOpen = tdbOpenFile(&db->failed, scratch, failedPath);
    return isPendingOpen && isDoneOpen && isFailedOpen;
}

b32 tdbSetRecordTexts(TransferRecord* record, MemoryStack* scratch, Str32 remoteName, Str32 remotePath, Str32 localPath)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer texts");
    Str8 remote = utf8FromStr32(scratch, remotePath);
    Str8 local = utf8FromStr32(scratch, localPath);
    b32 doTextsFit = remoteName.size && remoteName.size <= TDB_REMOTE_NAME_SIZE && remote.size && local.size &&
        remote.size + local.size <= TDB_RECORD_TEXT_SIZE;
    for (uptr i = 0; doTextsFit && i < remoteName.size; i += 1)
    {
        doTextsFit = remoteName.data[i] && remoteName.data[i] < 0x80;
    }

    if (doTextsFit)
    {
        memset(record->remoteName, 0, sizeof(record->remoteName));
        for (uptr i = 0; i < remoteName.size; i += 1)
        {
            record->remoteName[i] = (u8)remoteName.data[i];
        }

        record->remotePathSize = (u32)remote.size;
        record->localPathSize = (u32)local.size;
        memcpy(record->text, remote.data, remote.size);
        memcpy(record->text + remote.size, local.data, local.size);
        record->errorSize = 0;
    }

    mmStackRewind(scratch, mark);
    return doTextsFit;
}

static void tdbSetRecordError(TransferRecord* record, MemoryStack* scratch, Str32 error)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer error");
    Str8 text = utf8FromStr32(scratch, error);

    uptr pathsSize = record->remotePathSize + record->localPathSize;
    uptr size = TDB_RECORD_TEXT_SIZE - pathsSize;
    if (text.size <= size)
    {
        size = text.size;
    }
    else
    {
        // NOTE: Not in the middle of a character.
        while (size && (text.data[size] & 0xC0) == 0x80)
        {
            size -= 1;
        }
    }

    memcpy(record->text + pathsSize, text.data, size);
    record->errorSize = (u32)size;
    mmStackRewind(scratch, mark);
}

Str8 tdbGetRemoteName(const TransferRecord* record)
{
    Str8 name =
    {
        .data = (u8*)record->remoteName,
    };

    while (name.size < TDB_REMOTE_NAME_SIZE && record->remoteName[name.size])
    {
        name.size += 1;
    }
    return name;
}

Str8 tdbGetRemotePath(const TransferRecord* record)
{
    Str8 path =
    {
        .data = (u8*)record->text,
        .size = record->remotePathSize,
    };
    return path;
}

Str8 tdbGetLocalPath(const TransferRecord* record)
{
    Str8 path =
    {
        .data = (u8*)record->text + record->remotePathSize,
        .size = record->localPathSize,
    };
    return path;
}

Str8 tdbGetError(const TransferRecord* record)
{
    Str8 error =
    {
        .data = (u8*)record->text + record->remotePathSize + record->localPathSize,
        .size = record->errorSize,
    };
    return error;
}

static b32 tdbParseLine(MemoryStack* scratch, Str8 line, TransferRecord* record)
{
    Str32 noText = {0};
    JsonField fields[TransferField_Count] =
    {
        [TransferField_IsFinished] = jsonMakeNumberField("isFinished", 0),
        [TransferField_Direction] = jsonMakeTextField("direction", noText),
        [TransferField_Existing] = jsonMakeTextField("existing", noText),
        [TransferField_RemoteName] = jsonMakeTextField("remoteName", noText),
        [TransferField_Remote] = jsonMakeTextField("remote", noText),
        [TransferField_Local] = jsonMakeTextField("local", noText),
        [TransferField_Size] = jsonMakeNumberField("size", 0),
        [TransferField_S3Size] = jsonMakeNumberField("s3Size", 0),
        [TransferField_S3UploadTime] = jsonMakeNumberField("s3UploadTime", 0),
        [TransferField_LocalModifiedTime] = jsonMakeNumberField("localModifiedTime", 0),
        [TransferField_Error] = jsonMakeTextField("error", noText),
    };
    b32 isRead = jsonReadObjectLine(scratch, line, fields, ArrayCount(fields));
    if (!isRead)
    {
        return 0;
    }

    b32 isUpload = str32Equals(fields[TransferField_Direction].text, Str32Lit("upload"));
    if (!isUpload && !str32Equals(fields[TransferField_Direction].text, Str32Lit("download")))
    {
        return 0;
    }

    u32 existing = RemoteExisting_Count;
    for (u32 i = 0; i < RemoteExisting_Count; i += 1)
    {
        Str32 name = tdbGetExistingName(i);
        b32 isSameName = str32Equals(fields[TransferField_Existing].text, name);
        existing = isSameName ? i : existing;
    }
    if (existing == RemoteExisting_Count)
    {
        return 0;
    }

    record->isFinished = fields[TransferField_IsFinished].number != 0;
    record->existing = existing;
    record->direction = isUpload ? TransferDirection_Upload : TransferDirection_Download;
    record->size = fields[TransferField_Size].number;
    record->replacedVersion.size = fields[TransferField_S3Size].number;
    record->replacedVersion.uploadTimeSeconds = (i64)fields[TransferField_S3UploadTime].number;
    record->localModifiedTime100ns = (i64)fields[TransferField_LocalModifiedTime].number;

    b32 doTextsFit = tdbSetRecordTexts(record, scratch, fields[TransferField_RemoteName].text, fields[TransferField_Remote].text,
        fields[TransferField_Local].text);

    if (doTextsFit)
    {
        tdbSetRecordError(record, scratch, fields[TransferField_Error].text);
    }
    return doTextsFit;
}

static b32 tdbAppendLine(SysFile* file, MemoryStack* scratch, const TransferRecord* record)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer line");
    Str8 remoteNameUtf8 = tdbGetRemoteName(record);
    Str8 remotePathUtf8 = tdbGetRemotePath(record);
    Str8 localPathUtf8 = tdbGetLocalPath(record);
    Str8 errorUtf8 = tdbGetError(record);
    Str32 remoteName = utf8ToStr32(scratch, remoteNameUtf8);
    Str32 remotePath = utf8ToStr32(scratch, remotePathUtf8);
    Str32 localPath = utf8ToStr32(scratch, localPathUtf8);
    Str32 error = utf8ToStr32(scratch, errorUtf8);
    Str32 existingName = tdbGetExistingName(record->existing);
    b32 isUpload = record->direction == TransferDirection_Upload;
    JsonField fields[TransferField_Count] =
    {
        [TransferField_IsFinished] = jsonMakeNumberField("isFinished", record->isFinished != 0),
        [TransferField_Direction] = jsonMakeTextField("direction", isUpload ? Str32Lit("upload") : Str32Lit("download")),
        [TransferField_Existing] = jsonMakeTextField("existing", existingName),
        [TransferField_RemoteName] = jsonMakeTextField("remoteName", remoteName),
        [TransferField_Remote] = jsonMakeTextField("remote", remotePath),
        [TransferField_Local] = jsonMakeTextField("local", localPath),
        [TransferField_Size] = jsonMakeNumberField("size", record->size),
        [TransferField_S3Size] = jsonMakeNumberField("s3Size", record->replacedVersion.size),
        [TransferField_S3UploadTime] = jsonMakeNumberField("s3UploadTime", (u64)record->replacedVersion.uploadTimeSeconds),
        [TransferField_LocalModifiedTime] = jsonMakeNumberField("localModifiedTime", (u64)record->localModifiedTime100ns),
        [TransferField_Error] = jsonMakeTextField("error", error),
    };

    Str8 line = jsonWriteObjectLine(scratch, fields, ArrayCount(fields));
    b32 isAppended = remoteName.size && remotePath.size && localPath.size && line.size && sysAppendFile(file, line);

    mmStackRewind(scratch, mark);
    return isAppended;
}

b32 tdbAppendPending(TransferDb* db, MemoryStack* scratch, TransferDirection direction, RemoteExisting existing,
    RemoteVersion replacedVersion, Str32 remoteName, Str32 remotePath, Str32 localPath, uptr size, i64 localModifiedTime100ns)
{
    TransferRecord record =
    {
        .size = size,
        .direction = direction,
        .existing = existing,
        .replacedVersion = replacedVersion,
        .localModifiedTime100ns = localModifiedTime100ns,
    };
    return tdbSetRecordTexts(&record, scratch, remoteName, remotePath, localPath) && tdbAppendLine(&db->pending, scratch, &record);
}

// NOTE: The line at offset, without its newline, on stack. Empty on a file error.
static Str8 tdbReadLine(SysFile file, uptr offset, MemoryStack* stack)
{
    Str8 line = {0};
    uptr remainingSize = file.size - offset;
    uptr readSize = remainingSize < TDB_MAX_LINE_SIZE ? remainingSize : TDB_MAX_LINE_SIZE;
    u8* data = mmStackPush(stack, readSize);
    b32 isRead = data && sysReadAt(file, offset, data, readSize);
    if (!isRead)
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

// NOTE: The record of the first valid line from *offset on, and moves *offset past it. 0 at the end of the file, or on a
// file error: then *offset stays before the end.
static b32 tdbReadNext(TransferDb* db, SysFile file, uptr* offset, MemoryStack* scratch, TransferRecord* record)
{
    b32 isValid = 0;
    while (!isValid && *offset < file.size)
    {
        MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer line");
        Str8 line = tdbReadLine(file, *offset, scratch);
        isValid = line.data && tdbParseLine(scratch, line, record);
        mmStackRewind(scratch, mark);

        db->hasReadError |= !isValid;
        if (!line.data)
        {
            return 0;
        }
        record->id = *offset;
        *offset += line.size + 1;
    }
    return isValid;
}

b32 tdbReadNextPending(TransferDb* db, MemoryStack* scratch, TransferRecord* record)
{
    b32 isFound = tdbReadNext(db, db->pending, &db->nextPendingOffset, scratch, record);
    while (isFound && record->isFinished)
    {
        isFound = tdbReadNext(db, db->pending, &db->nextPendingOffset, scratch, record);
    }
    return isFound;
}

void tdbCancelPending(TransferDb* db, TransferRecord* record)
{
    record->isFinished = 1;
    b32 isMarked = sysWriteAt(db->pending, record->id + TDB_FINISHED_OFFSET, Str8Lit("1"));
    if (!isMarked)
    {
        db->hasWriteError = 1;
    }
}

static void tdbClearFile(TransferDb* db, SysFile* file)
{
    b32 isCleared = sysTruncateFile(file, 0);
    if (!isCleared)
    {
        db->hasWriteError = 1;
    }
}

void tdbClearPending(TransferDb* db)
{
    tdbClearFile(db, &db->pending);
    // NOTE: 0, or past every line when clearing failed: none of them runs any more.
    db->nextPendingOffset = db->pending.size;
}

void tdbClearDone(TransferDb* db)
{
    tdbClearFile(db, &db->done);
    db->doneChangeCount += 1;
}

void tdbClearFailed(TransferDb* db)
{
    tdbClearFile(db, &db->failed);
    db->failedChangeCount += 1;
}

// NOTE: Marked last: a crash in between runs the transfer again instead of losing it. A canceled one is marked already,
// and its line may be gone (tdbClearPending).
static void tdbFinishPending(TransferDb* db, SysFile* finishedFile, MemoryStack* scratch, TransferRecord* record)
{
    b32 isMarked = record->isFinished;
    record->isFinished = 1;
    b32 isSaved = tdbAppendLine(finishedFile, scratch, record);
    if (isSaved && !isMarked)
    {
        isSaved = sysWriteAt(db->pending, record->id + TDB_FINISHED_OFFSET, Str8Lit("1"));
    }
    if (!isSaved)
    {
        db->hasWriteError = 1;
    }
}

void tdbAppendDone(TransferDb* db, MemoryStack* scratch, TransferRecord* record)
{
    tdbFinishPending(db, &db->done, scratch, record);
    db->doneChangeCount += 1;
}

void tdbAppendFailed(TransferDb* db, MemoryStack* scratch, TransferRecord* record, Str32 error)
{
    tdbSetRecordError(record, scratch, error);
    tdbFinishPending(db, &db->failed, scratch, record);
    db->failedChangeCount += 1;
}

void tdbRestartFailed(TransferDb* db)
{
    db->nextFailedOffset = 0;
}

b32 tdbReadNextFailed(TransferDb* db, MemoryStack* scratch, TransferRecord* record)
{
    b32 isFound = tdbReadNext(db, db->failed, &db->nextFailedOffset, scratch, record);
    while (isFound && !record->isFinished)
    {
        isFound = tdbReadNext(db, db->failed, &db->nextFailedOffset, scratch, record);
    }
    return isFound;
}

void tdbRemoveFailed(TransferDb* db, u64 id)
{
    b32 isMarked = sysWriteAt(db->failed, id + TDB_FINISHED_OFFSET, Str8Lit("0"));
    db->hasWriteError |= !isMarked;
    db->failedChangeCount += 1;
}

void tdbTrimFailed(TransferDb* db, MemoryStack* scratch)
{
    TransferRecord record = {0};
    tdbRestartFailed(db);
    b32 isFound = tdbReadNextFailed(db, scratch, &record);
    // NOTE: Before the end after a file error: then some may be left.
    if (!isFound && db->nextFailedOffset == db->failed.size)
    {
        tdbClearFailed(db);
    }
}

static u32 tdbReadLatest(TransferDb* db, SysFile file, MemoryStack* scratch, TransferRecord* records, u32 maxRecordCount)
{
    if (!file.size)
    {
        return 0;
    }

    uptr tailSize = file.size < TDB_LATEST_READ_SIZE ? file.size : TDB_LATEST_READ_SIZE;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer file tail");
    u8* tail = mmStackPush(scratch, tailSize);
    b32 isRead = tail && sysReadAt(file, file.size - tailSize, tail, tailSize);
    if (!isRead)
    {
        db->hasReadError = 1;
        mmStackRewind(scratch, mark);
        return 0;
    }

    u32 recordCount = 0;
    uptr lineEnd = tailSize; // NOTE: Past the line's newline. Every line in the file has one.
    while (lineEnd && recordCount < maxRecordCount)
    {
        uptr lineStart = lineEnd - 1;
        while (lineStart && tail[lineStart - 1] != '\n')
        {
            lineStart -= 1;
        }
        // NOTE: The tail may start in the middle of its first line.
        if (!lineStart && tailSize < file.size)
        {
            break;
        }

        Str8 line =
        {
            .data = tail + lineStart,
            .size = lineEnd - 1 - lineStart,
        };
        TransferRecord* record = &records[recordCount];
        b32 isValid = tdbParseLine(scratch, line, record);
        db->hasReadError |= !isValid;
        if (isValid && record->isFinished)
        {
            record->id = file.size - tailSize + lineStart;
            recordCount += 1;
        }

        lineEnd = lineStart;
    }

    mmStackRewind(scratch, mark);
    return recordCount;
}

u32 tdbReadLatestDone(TransferDb* db, MemoryStack* scratch, TransferRecord* records, u32 maxRecordCount)
{
    return tdbReadLatest(db, db->done, scratch, records, maxRecordCount);
}

u32 tdbReadLatestFailed(TransferDb* db, MemoryStack* scratch, TransferRecord* records, u32 maxRecordCount)
{
    return tdbReadLatest(db, db->failed, scratch, records, maxRecordCount);
}

#undef MM_SCOPE_NAME
