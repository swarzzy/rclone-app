#pragma once

// One writer holds all three files. Open pending first as the single-instance guard.
#include "JsonlFile.h"

typedef JsonlRecordId TransferDbId;
typedef JsonlReader TransferReader;

typedef enum TransferState
{
    TransferState_Queued,
    TransferState_Running,
    TransferState_Done,
    TransferState_Failed,
    TransferState_Canceled,
    TransferState_Count
} TransferState;

typedef struct TransferRow TransferRow;

typedef struct TransferDb
{
    SysFile pending;
    SysFile done;
    SysFile failed;
} TransferDb;

// Saved with pending rows to select the remote and detect changed upload sources on restart.
typedef struct PendingMetadata
{
    Str32 remoteName;
    u64 modifiedTime;
} PendingMetadata;

b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 directory, b32 isScript);
TransferDbId tdbAppendPending(TransferDb* db, MemoryStack* scratch, const TransferRow* row, PendingMetadata metadata);
TransferDbId tdbAppendDone(TransferDb* db, MemoryStack* scratch, const TransferRow* row);
TransferDbId tdbAppendFailed(TransferDb* db, MemoryStack* scratch, const TransferRow* row);
b32 tdbSetState(TransferDb* db, TransferDbId id, TransferState state);

b32 tdbBeginPendingRead(TransferDb* db, TransferReader* reader, MemoryStack* stack);
b32 tdbBeginDoneRead(TransferDb* db, TransferReader* reader, MemoryStack* stack, u32 count, uptr chunkSize);
b32 tdbBeginFailedRead(TransferDb* db, TransferReader* reader, MemoryStack* stack, u32 count, uptr chunkSize);
b32 tdbNextLine(TransferReader* reader);
// Decode the current line. Skip malformed lines, stop on reader.failed.
b32 tdbReadPending(TransferReader* reader, TransferRow* row, PendingMetadata* metadata);
b32 tdbReadDone(TransferReader* reader, TransferRow* row);
b32 tdbReadFailed(TransferReader* reader, TransferRow* row);

// End only a successful scan. Discard an empty queue after startup validation.
b32 tdbEndRead(TransferReader* reader);
b32 tdbEndPendingRead(TransferReader* reader, b32 hasPending);
b32 tdbReadNextPending(TransferDb* db, MemoryStack* scratch, TransferDbId* cursor, TransferRow* row);
b32 tdbClearDone(TransferDb* db);
b32 tdbClearFailed(TransferDb* db);
