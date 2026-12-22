#pragma once

#include "Platform.h"

#define JSL_MAX_LINE_SIZE Kilobytes(256) // NOTE: Includes the newline.
#define JSL_MAX_WINDOW_SIZE Megabytes(256)
#define JSL_CHUNK_SIZE Kilobytes(64)

// File-local. Zero is invalid. Clearing the file invalidates all its IDs.
typedef struct JsonlRecordId
{
    u64 value;
} JsonlRecordId;

// A forward scan from zero for pending, or from the history window offset.
typedef struct JsonlReader
{
    SysFile* file;
    MemoryStack* stack;
    u8* chunk;
    uptr chunkStart;
    Str8 line;
    JsonlRecordId id;
    b32 exceedsLimit;
    uptr at;
    uptr completeSize; // NOTE: End of the last complete line, even if malformed.
    b32 failed; // NOTE: I/O or allocation error. Leave the file intact.
} JsonlReader;

JsonlRecordId jslAppend(SysFile* file, Str8 line, b32 flush);
b32 jslReplaceAfterPrefix(SysFile* file, JsonlRecordId id, Str8 prefix, Str8 value);
// A zero lineCount reads the entire file. Otherwise scan backwards to the newest lineCount records.
b32 jslBeginRead(JsonlReader* reader, MemoryStack* stack, SysFile* file, u32 lineCount, uptr chunkSize);
b32 jslBeginAt(JsonlReader* reader, MemoryStack* stack, SysFile* file, JsonlRecordId id);
JsonlRecordId jslNextId(const JsonlReader* reader);
b32 jslNextLine(JsonlReader* reader);
b32 jslTrimTornLine(JsonlReader* reader);
b32 jslClear(SysFile* file);
