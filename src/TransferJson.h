#pragma once

// Writes and parses one transfer as a JSON line, on the generic reader and writer in Json.h:
//
//     {"isFinished":0,"direction":"upload","remote":"bucket/a.txt","local":"C:\\a.txt","size":5}

#include "TransferDb.h"

// NOTE: Paths that fit a TransferRecord take at most JSON_ESCAPED_MAX times their size, and the rest is short.
#define TJSON_MAX_LINE_SIZE Kilobytes(32) // NOTE: Includes the newline.
// NOTE: isFinished comes first and is one digit, so it can be changed in place.
#define TJSON_FINISHED_OFFSET (sizeof("{\"isFinished\":") - 1)

// Includes the newline. Empty when the stack is full.
Str8 tjsonWriteLine(MemoryStack* stack, const TransferRecord* record);
// line has no newline. 0 when it isn't a valid transfer.
b32 tjsonParseLine(MemoryStack* scratch, Str8 line, TransferRecord* record);
