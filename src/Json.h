#pragma once

// A small reader for rclone's replies, not a general JSON parser. Strings decode to UTF-32.

#include "Memory.h"

typedef struct JsonReader
{
    const u8* at;
    const u8* end;
    b32 failed;
} JsonReader;

// Move to the end on failure so iteration stops.
void jsonFail(JsonReader* json);
// Skip whitespace so callers can check the value type or detect the end (0).
u8 jsonPeek(JsonReader* json);
// Compare reply field names directly against the raw key bytes.
b32 jsonKeyIs(Str8 key, const char* name);

// Start at '{' or '[' and read or skip each value before calling again. Stop at the closing delimiter or on failure.
b32 jsonNextMember(JsonReader* json, Str8* key);
b32 jsonNextItem(JsonReader* json);
// Walk past fields the caller does not use, including nested values.
void jsonSkipValue(JsonReader* json);

// Read the flags and signed counts in replies.
b32 jsonBool(JsonReader* json);
i64 jsonInteger(JsonReader* json);
// Decode text into the caller's stack so it can outlive the reply bytes.
Str32 jsonString(MemoryStack* stack, JsonReader* json);
