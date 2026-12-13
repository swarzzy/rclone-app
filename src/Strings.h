#pragma once

// Small string helpers: UTF-32 text (Str32), the form text is worked on in, and byte strings (Str8): paths and
// internal ASCII (STYLE.md).

#include "Base.h"
#include "Memory.h"

// NOTE: a then b, pushed on stack. Size 0 when the stack is full.
Str8 str8Concat(MemoryStack* stack, Str8 a, Str8 b);

// NOTE: Pushed on stack. Size 0 when the stack is full: compare sizes to tell a failed copy from an empty text.
Str32 str32Copy(MemoryStack* stack, Str32 text);
b32 str32Equals(Str32 a, Str32 b);
b32 str32StartsWith(Str32 s, Str32 prefix);
// NOTE: The path above this one, pointing into it: "a" of "a/b", "" (the root) of "a" and of "".
Str32 str32GetParentPath(Str32 path);
// NOTE: The value of a hex digit (0-9, a-f, A-F), -1 for any other character.
i32 str32HexDigit(u32 c);
