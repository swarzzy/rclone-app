#pragma once

// One writer holds all three files. Open pending first as the single-instance guard.
#include "Platform.h"

#define TDB_MAX_LINE_SIZE Kilobytes(256) // NOTE: Includes the newline.
#define TDB_MAX_WINDOW_SIZE Megabytes(256)
#define TDB_CHUNK_SIZE Kilobytes(64)

typedef struct TransferRow TransferRow;

typedef struct TransferDb
{
    SysFile pending;
    SysFile done;
    SysFile failed;
} TransferDb;

// Only history needs a backwards search to locate its newest rows.
typedef struct TransferDbWindow
{
    uptr offset;
    uptr completeSize;
    b32 exceedsLimit;
    b32 hasTornLine;
} TransferDbWindow;

// A forward scan from zero for pending, or from the history window offset.
typedef struct TransferReader
{
    SysFile file;
    MemoryStack* stack;
    u8* chunk;
    uptr chunkStart;
    Str8 line;
    uptr offset; // NOTE: Start of the current line.
    uptr at;
    uptr completeSize; // NOTE: End of the last complete line, even if malformed.
    b32 failed; // NOTE: I/O or allocation error. Leave the file intact.
} TransferReader;

// Saved with pending rows to select the remote and detect changed upload sources on restart.
typedef struct PendingMetadata
{
    Str32 remoteName;
    u64 modifiedTime;
} PendingMetadata;

b32 tdbOpen(TransferDb* db, MemoryStack* scratch, Str8 pendingPath, Str8 donePath, Str8 failedPath);
b32 tdbAppendPending(TransferDb* db, MemoryStack* scratch, const TransferRow* row, PendingMetadata metadata);
b32 tdbAppendDone(TransferDb* db, MemoryStack* scratch, const TransferRow* row);
b32 tdbAppendFailed(TransferDb* db, MemoryStack* scratch, const TransferRow* row);
b32 tdbSetState(TransferDb* db, uptr offset, const TransferRow* row);

b32 tdbGetWindow(SysFile* file, MemoryStack* stack, u32 lineCount, uptr chunkSize, TransferDbWindow* window);
b32 tdbBeginRead(TransferReader* reader, MemoryStack* stack, SysFile file, uptr offset);
b32 tdbNextLine(TransferReader* reader);
// Decode the current line. Skip malformed lines, stop on reader.failed.
b32 tdbReadPending(TransferReader* reader, TransferRow* row, PendingMetadata* metadata);
b32 tdbReadDone(TransferReader* reader, TransferRow* row);
b32 tdbReadFailed(TransferReader* reader, TransferRow* row);

b32 tdbTrimTornLine(SysFile* file, uptr completeSize);
b32 tdbClear(SysFile* file);
