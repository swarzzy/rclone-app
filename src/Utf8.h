#pragma once

// UTF-8 decoding and encoding.
//
// Broken input decodes to U+FFFD the way the Unicode Standard recommends (chapter 3, "U+FFFD Substitution of Maximal
// Subparts"): each maximal subpart, the longest start of a valid sequence before the bad byte, is one U+FFFD, and the
// bad byte starts the next character. So "\xE2\x82" cut short at the end is one U+FFFD, and "\xE2\x82" + 'A' is U+FFFD
// then 'A'. Overlong forms, surrogates (U+D800..U+DFFF) and anything past U+10FFFF are never valid.
//
// TESTS FIRST
// Every string the app shows or sends goes through here, and a bug here is silent: a wrong character, a swallowed one,
// a read past the end. So changes are heavily test-driven: write the failing test in tests/Utf8Tests.c first, see it
// fail, then change the code. Keep the brute-force tests (every codepoint, every short string) passing, and when you
// change a check, break it on purpose once to see a test catch it.

#include "Base.h"
#include "Memory.h"

#define UTF8_REPLACEMENT 0xFFFD
#define UTF8_MAX_BYTES 4

// NOTE: Returns the character at s[*at] and moves *at past it; *at must be inside s.
u32 utf8Decode(Str8 s, uptr* at);
// NOTE: Writes 1..4 bytes and returns how many. A surrogate or a value past U+10FFFF writes U+FFFD.
u32 utf8Encode(u32 codepoint, u8 out[UTF8_MAX_BYTES]);
// NOTE: Bytes s takes as UTF-8.
uptr utf8GetEncodedSize(Str32 s);
// NOTE: Stops before the first character that doesn't fit. Returns the bytes written, no NUL.
uptr utf8EncodeTruncated(u8* buffer, uptr capacity, Str32 s);

// NOTE: Stored UTF-8 to UTF-32 to work on, and back (STYLE.md), pushed on stack. Size 0 when the stack is full.
Str32 utf8ToStr32(MemoryStack* stack, Str8 s);
Str8 utf8FromStr32(MemoryStack* stack, Str32 s);

#define UTF8_TEXT_MAX 1024

// NOTE: NUL-terminated UTF-8 for a "%s" in a log line. Returned by value, so it needs no stack and the format stays
// checked: LogInfo("clicked %s", utf8Text(path).data).
typedef struct Utf8Text
{
    char data[UTF8_TEXT_MAX];
} Utf8Text;

// NOTE: Cut before the first character that doesn't fit.
Utf8Text utf8Text(Str32 s);
