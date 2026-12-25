#pragma once

// Three files of fixed 4 KB records: pending, done and failed transfers, each in the order they were added. A finished
// transfer is appended to done or failed, then marked finished in pending. Nothing removes a record yet.
#include "Platform.h"

#define XFER_RECORD_TEXT_SIZE 4064 // NOTE: Fills a TransferRecord up to 4 KB.

typedef enum TransferDirection
{
    TransferDirection_Download,
    TransferDirection_Upload,
    TransferDirection_Count
} TransferDirection;

// Stored in the files as is, and held by the transfer manager's slots.
typedef struct TransferRecord
{
    uptr size;
    uptr pendingOffset; // NOTE: Its place in the pending file. Set when read.
    b32 isFinished; // NOTE: Moved to done or failed: reading pending skips it.
    TransferDirection direction;
    u32 remotePathSize;
    u32 localPathSize;
    u8 text[XFER_RECORD_TEXT_SIZE]; // NOTE: UTF-8: the remote path, then the local path.
} TransferRecord;
_Static_assert(sizeof(TransferRecord) == Kilobytes(4), "XFER_RECORD_TEXT_SIZE must fill the record");

typedef struct TransferDb
{
    SysFile pending;
    SysFile done;
    SysFile failed;
    uptr nextReadOffset; // NOTE: The record tdbReadNextPending returns next.
    b32 hasReadError; // NOTE: A record couldn't be read or is malformed.
    b32 hasWriteError; // NOTE: A finished transfer couldn't be saved. It may run again after a restart.
} TransferDb;

// Reading starts at the first record. Cuts off records an earlier run left half-written.
b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 pendingPath, Str8 donePath, Str8 failedPath);
// 0 when both paths take more than XFER_RECORD_TEXT_SIZE or the write failed.
b32 tdbAppendPending(TransferDb* db, MemoryStack* scratch, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size);
// 0 when every record was read, or on a file error (hasReadError). Skips finished and malformed records.
b32 tdbReadNextPending(TransferDb* db, TransferRecord* record);
// Move a record tdbReadNextPending returned. A failure sets hasWriteError.
void tdbAppendDone(TransferDb* db, TransferRecord* record);
void tdbAppendFailed(TransferDb* db, TransferRecord* record);
