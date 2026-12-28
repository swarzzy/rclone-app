#pragma once

// The pending, done and failed transfers, each in the order they were added, kept on disk. A finished transfer moves from
// pending to done or failed. A canceled one is dropped.

#include "Platform.h"
#include "RemoteFileSource.h"

#define TDB_REMOTE_NAME_SIZE 16
#define TDB_RECORD_TEXT_SIZE 4016 // NOTE: Fills a TransferRecord up to 4 KB.

typedef enum TransferDirection
{
    TransferDirection_Download,
    TransferDirection_Upload,
    TransferDirection_Count
} TransferDirection;

// A transfer in memory: the transfer manager's slots hold these.
typedef struct TransferRecord
{
    uptr size;
    u64 id; // NOTE: Set by the reads below. Only for passing back to TransferDb.
    RemoteVersion replacedVersion; // NOTE: Uploads: what S3 held when the user chose the file, zeroed when nothing.
    i64 localModifiedTime100ns; // NOTE: Uploads: Unix time in 100 ns, when the user chose the file, like size. 0 when unknown.
    b32 isFinished; // NOTE: Moved to done or failed, or canceled.
    TransferDirection direction;
    RemoteExisting existing;
    u8 remoteName[TDB_REMOTE_NAME_SIZE]; // NOTE: Its name in remotes.ini. ASCII, zeroes after its end.
    u32 remotePathSize;
    u32 localPathSize;
    u32 errorSize;
    u8 text[TDB_RECORD_TEXT_SIZE]; // NOTE: UTF-8: the remote path, the local path, then the error.
} TransferRecord;

_Static_assert(sizeof(TransferRecord) == Kilobytes(4), "TDB_RECORD_TEXT_SIZE must fill the record");

// Callers read only the change counts and the errors.
typedef struct TransferDb
{
    SysFile pending;
    SysFile done;
    SysFile failed;
    uptr nextPendingOffset; // NOTE: Where tdbReadNextPending reads next.
    uptr nextFailedOffset; // NOTE: Where tdbReadNextFailed reads next.
    u32 doneChangeCount; // NOTE: Grows when tdbReadLatestDone may return something else than before.
    u32 failedChangeCount; // NOTE: The same for tdbReadLatestFailed.
    b32 hasReadError; // NOTE: A transfer couldn't be read or is malformed.
    b32 hasWriteError; // NOTE: A finished or canceled transfer couldn't be saved, or a list cleared. It may be back after
                      // a restart.
} TransferDb;

// Reading starts at the oldest transfer. Drops one an earlier run left half-written. 0 when a file couldn't be opened:
// the others still work, and saving to that one fails.
b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 pendingPath, Str8 donePath, Str8 failedPath);
// 0 when a text is empty, the name isn't ASCII or is longer than TDB_REMOTE_NAME_SIZE, or both paths take more than
// TDB_RECORD_TEXT_SIZE.
b32 tdbSetRecordTexts(TransferRecord* record, MemoryStack* scratch, Str32 remoteName, Str32 remotePath, Str32 localPath);
Str8 tdbGetRemoteName(const TransferRecord* record);
Str8 tdbGetRemotePath(const TransferRecord* record);
Str8 tdbGetLocalPath(const TransferRecord* record);
// Why it failed, cut to the space the paths leave. Empty when it didn't.
Str8 tdbGetError(const TransferRecord* record);
// 0 when tdbSetRecordTexts fails or the write failed.
b32 tdbAppendPending(TransferDb* db, MemoryStack* scratch, TransferDirection direction, RemoteExisting existing,
    RemoteVersion replacedVersion, Str32 remoteName, Str32 remotePath, Str32 localPath, uptr size, i64 localModifiedTime100ns);
// The next pending transfer, oldest first. 0 when all were read, or on a file error (hasReadError). Skips finished and
// malformed ones.
b32 tdbReadNextPending(TransferDb* db, MemoryStack* scratch, TransferRecord* record);
// Move a record tdbReadNextPending returned. A failure sets hasWriteError.
void tdbAppendDone(TransferDb* db, MemoryStack* scratch, TransferRecord* record);
void tdbAppendFailed(TransferDb* db, MemoryStack* scratch, TransferRecord* record, Str32 error);
// Drop a record tdbReadNextPending returned: it doesn't come back after a restart. A failure sets hasWriteError.
// tdbAppendDone still takes it, for a copy that completed anyway.
void tdbCancelPending(TransferDb* db, TransferRecord* record);
// Drop all transfers of a list. A failure sets hasWriteError. Records read from pending before must have been canceled.
void tdbClearPending(TransferDb* db);
void tdbClearDone(TransferDb* db);
void tdbClearFailed(TransferDb* db);
// tdbReadNextFailed starts at the oldest failed transfer again.
void tdbRestartFailed(TransferDb* db);
// The next failed transfer, oldest first. 0 when all were read, or on a file error (hasReadError). Skips removed and
// malformed ones.
b32 tdbReadNextFailed(TransferDb* db, MemoryStack* scratch, TransferRecord* record);
// Take a transfer out of failed, by the id of its record read from there. To retry it, append it to pending first: a crash
// in between leaves it in both. A failure sets hasWriteError.
void tdbRemoveFailed(TransferDb* db, u64 id);
// Call after the last tdbRemoveFailed: frees the disk space when no failed transfer is left. Restarts tdbReadNextFailed.
void tdbTrimFailed(TransferDb* db, MemoryStack* scratch);
// Fill records with the last transfers of a list, newest first, and return how many: at most maxRecordCount, fewer when
// their texts are long. Skip removed and malformed ones (hasReadError).
u32 tdbReadLatestDone(TransferDb* db, MemoryStack* scratch, TransferRecord* records, u32 maxRecordCount);
u32 tdbReadLatestFailed(TransferDb* db, MemoryStack* scratch, TransferRecord* records, u32 maxRecordCount);
