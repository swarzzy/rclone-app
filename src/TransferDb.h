#pragma once

// One JSONL file of finished transfers. The failed file also stores cancellations and partial progress.
#include "Platform.h"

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
    b32 isFailedHistory;
} TransferDbWindow;

TransferDb tdbOpen(MemoryStack* scratch, Str8 path, b32 isFailedHistory);
b32 tdbAppend(TransferDb* db, MemoryStack* scratch, const TransferRow* row, uptr* offset);
b32 tdbClear(TransferDb* db);

// Drops a torn final line and reads the last lineCount complete lines onto stack.
b32 tdbGetWindow(TransferDb* db, MemoryStack* stack, u32 lineCount, uptr chunkSize, TransferDbWindow* window);
// Consumes one line. Returns 0 for a malformed line. Row text lives on stack.
b32 tdbReadRow(TransferDbWindow* window, MemoryStack* stack, TransferRow* row);
