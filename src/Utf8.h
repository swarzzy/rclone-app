#pragma once

// UTF-8 decoding and encoding.
//
// Broken input decodes to U+FFFD the way the Unicode Standard recommends (chapter 3, "U+FFFD Substitution of Maximal
// Subparts"): each maximal subpart, the longest start of a valid sequence before the bad byte, is one U+FFFD, and the
// bad byte starts the next character. So "\xE2\x82" cut short at the end is one U+FFFD, and "\xE2\x82" + 'A' is U+FFFD
// then 'A'. Overlong forms, surrogates (U+D800..U+DFFF) and anything past U+10FFFF are never valid.
//
// TESTS FIRST
// Every string the app draws or edits goes through here, and a bug here is silent: a wrong character, a swallowed one,
// a read past the end. So changes are heavily test-driven: write the failing test in tests/Utf8Tests.c first, see it
// fail, then change the code. Keep the brute-force tests (every codepoint, every short string) passing, and when you
// change a check, break it on purpose once to see a test catch it.

#include "Base.h"

#define UTF8_REPLACEMENT 0xFFFD
#define UTF8_MAX_BYTES 4

// NOTE: Returns the character at text.data[*offset] and moves *offset past it; *offset must be inside text.
u32 utf8Decode(Str8 text, uptr* offset);
// NOTE: Writes 1..4 bytes and returns how many. A surrogate or a value past U+10FFFF writes U+FFFD.
u32 utf8Encode(u32 codepoint, u8 out[UTF8_MAX_BYTES]);

b32 utf8IsValid(Str8 text);

// NOTE: These find characters by their first byte, so text should be valid; they stay inside it either way.
// The start of the character that holds the byte at offset. text.size stays text.size.
uptr utf8GetCharStart(Str8 text, uptr offset);
// The start of the character after the one at offset; offset must be inside text.
uptr utf8GetNextCharStart(Str8 text, uptr offset);
// In characters.
uptr utf8GetLength(Str8 text);
// text, or its start of at most maxSize bytes, without a part of a character at the end.
Str8 utf8Cut(Str8 text, uptr maxSize);
