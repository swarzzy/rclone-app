#pragma once

// Small string helpers. They scan bytes for ASCII; Utf8.h has those that step or cut by character.

#include "Base.h"
#include "Memory.h"
#include "Platform.h"

// NOTE: a then b, pushed on stack. Size 0 when the stack is full.
Str8 str8Concat(MemoryStack* stack, Str8 a, Str8 b);
// NOTE: printf-style (stb_sprintf), pushed on stack. Size 0 when the stack is full.
PrintfFormat(2, 3)
Str8 str8Format(MemoryStack* stack, const char* format, ...);

b32 str8Equals(Str8 a, Str8 b);
b32 str8StartsWith(Str8 text, Str8 prefix);
// NOTE: The path above this one, pointing into it: "a" of "a/b", "" (the root) of "a" and of "".
Str8 str8GetParentPath(Str8 path);
// NOTE: The value of a hex digit (0-9, a-f, A-F), -1 for any other character.
i32 str8GetHexDigitValue(u32 character);
