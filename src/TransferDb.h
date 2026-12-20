#pragma once

// One JSONL file of finished transfers. The failed file also stores cancellations and partial progress.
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

TransferDb tdbOpen(MemoryStack* scratch, Str8 path, b32 isFailedHistory);
b32 tdbAppend(TransferDb* db, MemoryStack* scratch, const TransferRow* row, uptr* offset);
b32 tdbClear(TransferDb* db);

// Reads the last lineCount complete lines onto stack without changing the file.
b32 tdbGetWindow(TransferDb* db, MemoryStack* stack, u32 lineCount, uptr chunkSize, TransferDbWindow* window);
b32 tdbTrimTornLine(TransferDb* db, uptr completeSize);
// Consumes one line. Skip malformed lines, stop on hasAllocationError. Row text lives on stack.
b32 tdbReadRow(TransferDbWindow* window, MemoryStack* stack, TransferRow* row);
