#pragma once

// Three files of JSON lines: pending, done and failed transfers, each in the order they were added. A finished transfer
// is appended to done or failed, then marked finished in pending. A canceled one is only marked.
// Retrying a failed one appends it to pending again and sets its isFinished in failed to 0.
//
//     {"isFinished":0,"direction":"upload","existing":"overwrite","remoteName":"Home","remote":"bucket/a.txt",
//      "local":"C:\\a.txt","size":5,"s3Size":4,"s3UploadTime":1765000000,
//      "localModifiedTime":17650000001234567,"error":""}
//
// s3Size and s3UploadTime are the version an upload may replace. Lines of older builds have neither: no file.
// size and localModifiedTime are the local file an upload may send. Without the time (older builds, a file that was missing) it
// isn't checked.

#include "Platform.h"
#include "RemoteFileSource.h"

#define TDB_LATEST_READ_SIZE Kilobytes(256)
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
    uptr lineOffset; // NOTE: Its line in the file it was read from.
    RemoteVersion replacedVersion; // NOTE: Uploads: what S3 held when the user chose the file, zeroed when nothing.
    i64 localModifiedTime; // NOTE: Uploads: Unix time in 100 ns, when the user chose the file, like size. 0 when unknown.
    b32 isFinished; // NOTE: In pending: moved to done or failed, or canceled. In failed: 0 once it was retried.
    TransferDirection direction;
    RemoteExisting existing;
    u8 remoteName[TDB_REMOTE_NAME_SIZE]; // NOTE: Its name in remotes.ini. ASCII, zeroes after its end.
    u32 remotePathSize;
    u32 localPathSize;
    u32 errorSize;
    u8 text[TDB_RECORD_TEXT_SIZE]; // NOTE: UTF-8: the remote path, the local path, then the error.
} TransferRecord;
_Static_assert(sizeof(TransferRecord) == Kilobytes(4), "TDB_RECORD_TEXT_SIZE must fill the record");

typedef struct TransferDb
{
    SysFile pending;
    SysFile done;
    SysFile failed;
    uptr nextReadOffset; // NOTE: The line tdbReadNextPending returns next.
    b32 hasReadError; // NOTE: A line couldn't be read or is malformed.
    b32 hasWriteError; // NOTE: A finished or canceled transfer couldn't be saved, or a file cleared. It may be back after
                      // a restart.
} TransferDb;

// Reading starts at the first line. Cuts off lines an earlier run left half-written. 0 when a file couldn't be opened:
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
    RemoteVersion replacedVersion, Str32 remoteName, Str32 remotePath, Str32 localPath, uptr size, i64 localModifiedTime);
// 0 when every line was read, or on a file error (hasReadError). Skips finished and malformed lines.
b32 tdbReadNextPending(TransferDb* db, MemoryStack* scratch, TransferRecord* record);
// Move a record tdbReadNextPending returned. A failure sets hasWriteError.
void tdbAppendDone(TransferDb* db, MemoryStack* scratch, TransferRecord* record);
void tdbAppendFailed(TransferDb* db, MemoryStack* scratch, TransferRecord* record, Str32 error);
// Drop a record tdbReadNextPending returned: it doesn't come back after a restart. A failure sets hasWriteError.
// tdbAppendDone still takes it, for a copy that completed anyway.
void tdbCancelPending(TransferDb* db, TransferRecord* record);
// Empty a file. A failure sets hasWriteError. Records read from pending before must have been canceled.
void tdbClearPending(TransferDb* db);
void tdbClearDone(TransferDb* db);
void tdbClearFailed(TransferDb* db);
// The failed transfer at or after *offset, oldest first, and moves *offset past it. 0 at the end, or on a file error
// (hasReadError). Skips retried and malformed lines.
b32 tdbReadNextFailed(TransferDb* db, uptr* offset, MemoryStack* scratch, TransferRecord* record);
// Take the one at lineOffset out of failed. Append it to pending first: a crash in between leaves it in both files. A failure
// sets hasWriteError.
void tdbRemoveFailed(TransferDb* db, uptr lineOffset);
// Empties failed when every transfer in it was retried.
void tdbTrimFailed(TransferDb* db, MemoryStack* scratch);
// Fill records with the last transfers of a file but the retried ones, newest first, and return how many: at most maxRecordCount, and only
// those in the file's last TDB_LATEST_READ_SIZE bytes. Skip malformed lines (hasReadError).
u32 tdbReadLatestDone(TransferDb* db, MemoryStack* scratch, TransferRecord* records, u32 maxRecordCount);
u32 tdbReadLatestFailed(TransferDb* db, MemoryStack* scratch, TransferRecord* records, u32 maxRecordCount);
