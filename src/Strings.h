#pragma once

// Small helpers for UTF-32 strings (Str32), the form text is worked on in (STYLE.md).

#include "Base.h"

b32 str32Equals(Str32 a, Str32 b);
b32 str32StartsWith(Str32 s, Str32 prefix);
// NOTE: The value of a hex digit (0-9, a-f, A-F), -1 for any other character.
i32 str32HexDigit(u32 c);
