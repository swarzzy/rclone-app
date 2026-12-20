#pragma once

// One JSONL file of pending or finished transfers. The failed file also stores cancellations and partial progress.
#include "Platform.h"

#define TDB_MAX_LINE_SIZE Kilobytes(256) // NOTE: Includes the newline.
#define TDB_MAX_WINDOW_SIZE Megabytes(256)

typedef struct TransferRow TransferRow;

typedef struct TransferDb
{
    SysFile file;
    b32 isFailedHistory;
} TransferDb;

typedef struct TransferDbWindow
{
    Str8 remaining;
    uptr offset; // NOTE: File offset of the next line.
    uptr completeSize; // NOTE: File size through the last newline.
    b32 exceedsLimit;
    b32 hasTornLine;
    b32 hasAllocationError;
    b32 isFailedHistory;
} TransferDbWindow;

typedef struct PendingSource
{
    Str32 remoteName;
    u64 modifiedTime;
} PendingSource;

typedef struct PendingReader
{
    u8* chunk;
    u8* line;
    uptr at;
    uptr completeSize;
} PendingReader;

TransferDb tdbOpen(MemoryStack* scratch, Str8 path, b32 isFailedHistory);
b32 tdbAppend(TransferDb* db, MemoryStack* scratch, const TransferRow* row, const PendingSource* source, uptr* offset);
b32 tdbClear(TransferDb* db);

b32 tdbSetState(TransferDb* db, uptr offset, const TransferRow* row);
b32 tdbBeginPending(PendingReader* reader, MemoryStack* stack);
// Fills source only for a valid pending entry. The caller decides whether to trim to completeSize.
b32 tdbReadPending(TransferDb* db, PendingReader* reader, MemoryStack* stack, TransferRow* row, PendingSource* source, uptr* offset);

// Reads the last lineCount complete lines onto stack without changing the file.
b32 tdbGetWindow(TransferDb* db, MemoryStack* stack, u32 lineCount, uptr chunkSize, TransferDbWindow* window);
b32 tdbTrimTornLine(TransferDb* db, uptr completeSize);
// Consumes one line. Skip malformed lines, stop on hasAllocationError. Row text lives on stack.
b32 tdbReadRow(TransferDbWindow* window, MemoryStack* stack, TransferRow* row);
