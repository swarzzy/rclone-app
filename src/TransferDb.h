#pragma once

// A file of pending transfers: fixed 4 KB records in the order they were added. Nothing removes a record yet.
#include "Platform.h"

#define XFER_RECORD_TEXT_SIZE 4036 // NOTE: Fills a TransferRecord up to 4 KB.
#define XFER_ERROR_RESERVED_SIZE 512
#define XFER_MAX_PATHS_SIZE (XFER_RECORD_TEXT_SIZE - XFER_ERROR_RESERVED_SIZE) // NOTE: Both paths, UTF-8.

typedef enum TransferDirection
{
    TransferDirection_Download,
    TransferDirection_Upload,
    TransferDirection_Count
} TransferDirection;

typedef enum TransferState
{
    TransferState_Queued,
    TransferState_Running,
    TransferState_Done,
    TransferState_Failed,
    TransferState_Canceled,
    TransferState_Count
} TransferState;

// The record's place in the file, from 1. Zero is invalid.
typedef struct TransferDbId
{
    u64 value;
} TransferDbId;

// Stored in the file as is, and held by the transfer manager's slots.
typedef struct TransferRecord
{
    TransferDbId dbId;
    uptr size;
    uptr bytesDone;
    i64 jobId; // NOTE: Slots only.
    b32 isUsed; // NOTE: Slots only.
    TransferState state;
    TransferDirection direction;
    u32 transferId; // NOTE: Slots only: an id for the row's widgets.
    u32 remotePathSize;
    u32 localPathSize;
    u32 errorSize;
    u8 text[XFER_RECORD_TEXT_SIZE]; // NOTE: UTF-8: the remote path, the local path, the error.
} TransferRecord;
_Static_assert(sizeof(TransferRecord) == Kilobytes(4), "XFER_RECORD_TEXT_SIZE must fill the record");

typedef struct TransferDb
{
    SysFile file;
    uptr nextReadOffset; // NOTE: The record tdbReadNextPending returns next.
    b32 hasReadError; // NOTE: A record couldn't be read or is malformed.
} TransferDb;

// Reading starts at the first record. Cuts off a record an earlier run left half-written.
b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 path);
// 0 when both paths take more than XFER_MAX_PATHS_SIZE or the write failed.
b32 tdbAppendPending(TransferDb* db, MemoryStack* scratch, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size);
// 0 when every record was read, or on a file error (hasReadError). Skips malformed records.
b32 tdbReadNextPending(TransferDb* db, TransferRecord* record);
