#pragma once

#include "Base.h"

typedef struct IniReader
{
    Str8 remaining;
    b32 hasStarted;
    b32 hasInvalidLine;
} IniReader;

typedef struct IniEntry
{
    b32 isSection;
    Str8 key;
    Str8 value;
} IniEntry;

typedef struct IniWriter
{
    u8* buffer;
    uptr capacity;
    uptr size;
} IniWriter;

// NOTE: Entries point into the source. Values preserve spaces and everything after the first '='.
b32 iniReadNext(IniReader* reader, IniEntry* entry);
b32 iniEquals(Str8 text, const char* literal);
// NOTE: An invalid entry or insufficient capacity leaves the output unchanged.
b32 iniWriteSection(IniWriter* writer, Str8 name);
b32 iniWriteValue(IniWriter* writer, Str8 key, Str8 value);
