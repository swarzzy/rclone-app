#pragma once

// Streaming JSON reader. Check failure and end after reading one value. Keys retain their raw escapes.

#include "Memory.h"

typedef struct JsonReader
{
    const u8* at;
    const u8* end;
    b32 failed;
    b32 hasAllocationError;
    b32 afterValue;
    u32 depth;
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
// Any number, a fraction or exponent included.
f64 jsonNumber(JsonReader* json);
// Decode text into the caller's stack so it can outlive the reply bytes.
Str32 jsonString(MemoryStack* stack, JsonReader* json);

#define JSON_ESCAPED_MAX 6
// Reserve JSON_ESCAPED_MAX bytes per input byte. Returns the end, without quotes or terminator.
char* jsonEscape(char* at, const u8* s, uptr size);

// One JSONL object with UTF-8 field names and UTF-32 text or unsigned integer values.
typedef struct JsonField
{
    const char* name;
    Str32 text;
    u64 number;
    b32 isNumber;
    b32 isOptional; // NOTE: Reading keeps its value when the object has no such member.
} JsonField;

JsonField jsonMakeTextField(const char* name, Str32 value);
JsonField jsonMakeNumberField(const char* name, u64 value);
// Includes the newline. Empty on allocation failure.
Str8 jsonWriteObjectLine(MemoryStack* stack, const JsonField* fields, uptr count);
// Reads such an object back: fills the value of each field from the member with its name, text on stack. Skips other
// members. 0 when the JSON is invalid, a field that isn't optional is missing or a value has the wrong type.
b32 jsonReadObjectLine(MemoryStack* stack, Str8 line, JsonField* fields, uptr count);
