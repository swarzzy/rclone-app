// UTF-8 decoding and encoding (Utf8.c).

// NOTE: Decodes all of bytes into out and returns the character count.
static u32 testUtf8DecodeAll(const char* bytes, uptr size, u32* characters, u32 capacity)
{
    Str8 text =
    {
        .data = (u8*)bytes,
        .size = size,
    };
    uptr offset = 0;
    u32 count = 0;
    while (offset < text.size && count < capacity)
    {
        characters[count] = utf8Decode(text, &offset);
        count += 1;
    }
    return count;
}

// NOTE: Expects bytes to decode to exactly the expected characters.
#define ExpectDecode(bytes, ...) \
    do { \
        u32 expected_[] = {__VA_ARGS__}; \
        u32 got_[16] = {0}; \
        u32 count_ = testUtf8DecodeAll(bytes, sizeof(bytes) - 1, got_, ArrayCount(got_)); \
        ExpectEq(count_, ArrayCount(expected_)); \
        for (u32 i_ = 0; i_ < count_ && i_ < ArrayCount(expected_); i_ += 1) \
        { \
            ExpectEq(got_[i_], expected_[i_]); \
        } \
    } while (0)

#define R UTF8_REPLACEMENT

Test(Utf8DecodeValid)
{
    ExpectDecode("A", 'A');
    ExpectDecode("\x00", 0);
    ExpectDecode("\x7F", 0x7F);
    // NOTE: The first and last character of every length, and the ones around the surrogates.
    ExpectDecode("\xC2\x80", 0x80);
    ExpectDecode("\xDF\xBF", 0x7FF);
    ExpectDecode("\xE0\xA0\x80", 0x800);
    ExpectDecode("\xED\x9F\xBF", 0xD7FF);
    ExpectDecode("\xEE\x80\x80", 0xE000);
    ExpectDecode("\xEF\xBF\xBD", 0xFFFD);
    ExpectDecode("\xEF\xBF\xBF", 0xFFFF);
    ExpectDecode("\xF0\x90\x80\x80", 0x10000);
    ExpectDecode("\xF4\x8F\xBF\xBF", 0x10FFFF);
    ExpectDecode("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z", 'a', 0xE9, 0x20AC, 0x1F600, 'z');

    // NOTE: Noncharacters, private use and the BOM are valid characters, decoded like any other.
    ExpectDecode("\xEF\xBF\xBE", 0xFFFE);
    ExpectDecode("\xEF\xB7\x90", 0xFDD0);
    ExpectDecode("\xF4\x8F\xBF\xBE", 0x10FFFE);
    ExpectDecode("\xEE\x80\x80", 0xE000);
    ExpectDecode("\xF3\xB0\x80\x80", 0xF0000);
    ExpectDecode("\xEF\xBB\xBF" "A", 0xFEFF, 'A');

    // NOTE: NUL is a character, not the end: the length decides.
    ExpectDecode("A\x00" "B", 'A', 0, 'B');
    ExpectDecode("\xE2\x00\xAC", R, 0, R);
    ExpectDecode("\xC3\x00", R, 0);
}

Test(Utf8DecodeStaysInside)
{
    // NOTE: A valid sequence cut by the string's length, with the rest of it right after: never read past the end.
    u8 bytes[] = {0xF0, 0x9F, 0x98, 0x80};
    for (uptr size = 1; size < 4; size += 1)
    {
        Str8 text =
        {
            .data = bytes,
            .size = size,
        };
        uptr offset = 0;
        ExpectEq(utf8Decode(text, &offset), UTF8_REPLACEMENT);
        ExpectEq(offset, size);
    }

    // NOTE: Decoding starts at *offset, not at 0, and from the middle of a character every continuation byte is U+FFFD.
    Str8 text =
    {
        .data = bytes,
        .size = 4,
    };
    uptr offset = 1;
    ExpectEq(utf8Decode(text, &offset), UTF8_REPLACEMENT);
    ExpectEq(offset, 2);
    ExpectEq(utf8Decode(text, &offset), UTF8_REPLACEMENT);
    ExpectEq(offset, 3);
    ExpectEq(utf8Decode(text, &offset), UTF8_REPLACEMENT);
    ExpectEq(offset, 4);
    offset = 0;
    ExpectEq(utf8Decode(text, &offset), 0x1F600);
    ExpectEq(offset, 4);
}

Test(Utf8DecodeBroken)
{
    // NOTE: Bytes that never start a character: continuation bytes, overlong leads C0 and C1, F5..FF.
    ExpectDecode("\x80", R);
    ExpectDecode("\xBF", R);
    ExpectDecode("\xC0\xAF", R, R);
    ExpectDecode("\xC1\xBF", R, R);
    ExpectDecode("\xF5\x80\x80\x80", R, R, R, R);
    ExpectDecode("\xFF" "A", R, 'A');

    // NOTE: Overlong forms, surrogates and values past U+10FFFF fail at the second byte, so every byte is one U+FFFD.
    ExpectDecode("\xE0\x80\xAF", R, R, R);
    ExpectDecode("\xE0\x9F\xBF", R, R, R);
    ExpectDecode("\xF0\x80\x80\xAF", R, R, R, R);
    ExpectDecode("\xF0\x8F\xBF\xBF", R, R, R, R);
    ExpectDecode("\xED\xA0\x80", R, R, R);
    ExpectDecode("\xED\xBF\xBF", R, R, R);
    ExpectDecode("\xED\xA0\xBD\xED\xB8\x80", R, R, R, R, R, R); // NOTE: A UTF-16 pair encoded as two (CESU-8).
    ExpectDecode("\xF4\x90\x80\x80", R, R, R, R);

    // NOTE: A valid start cut short is one U+FFFD, and the byte that cut it starts the next character.
    ExpectDecode("\xC3", R);
    ExpectDecode("\xE2\x82", R);
    ExpectDecode("\xF0\x9F\x98", R);
    ExpectDecode("\xE2\x82" "A", R, 'A');
    ExpectDecode("\xF0\x9F\x98" "\xC3\xA9", R, 0xE9);
    ExpectDecode("\xE2\xE2\x82\xAC", R, 0x20AC);

    // NOTE: The example in the Unicode Standard, table 3-8.
    ExpectDecode("\x61\xF1\x80\x80\xE1\x80\xC2\x62\x80\x63\x80\xBF\x64", 'a', R, R, R, 'b', R, 'c', R, R, 'd');
}

Test(Utf8Encode)
{
    u8 encoded[UTF8_MAX_BYTES] = {0};
    ExpectEq(utf8Encode('A', encoded), 1);
    ExpectEq(encoded[0], 'A');
    ExpectEq(utf8Encode(0x20AC, encoded), 3);
    Expect(memcmp(encoded, "\xE2\x82\xAC", 3) == 0);
    ExpectEq(utf8Encode(0x10FFFF, encoded), 4);
    Expect(memcmp(encoded, "\xF4\x8F\xBF\xBF", 4) == 0);

    // NOTE: Both sides of every length change.
    ExpectEq(utf8Encode(0, encoded), 1);
    ExpectEq(encoded[0], 0);
    ExpectEq(utf8Encode(0x7F, encoded), 1);
    ExpectEq(encoded[0], 0x7F);
    ExpectEq(utf8Encode(0x80, encoded), 2);
    Expect(memcmp(encoded, "\xC2\x80", 2) == 0);
    ExpectEq(utf8Encode(0x7FF, encoded), 2);
    Expect(memcmp(encoded, "\xDF\xBF", 2) == 0);
    ExpectEq(utf8Encode(0x800, encoded), 3);
    Expect(memcmp(encoded, "\xE0\xA0\x80", 3) == 0);
    ExpectEq(utf8Encode(0xD7FF, encoded), 3);
    Expect(memcmp(encoded, "\xED\x9F\xBF", 3) == 0);
    ExpectEq(utf8Encode(0xE000, encoded), 3);
    Expect(memcmp(encoded, "\xEE\x80\x80", 3) == 0);
    ExpectEq(utf8Encode(0xFFFF, encoded), 3);
    Expect(memcmp(encoded, "\xEF\xBF\xBF", 3) == 0);
    ExpectEq(utf8Encode(0x10000, encoded), 4);
    Expect(memcmp(encoded, "\xF0\x90\x80\x80", 4) == 0);

    // NOTE: What has no UTF-8 form writes U+FFFD.
    u32 invalidCodepoints[] = {0xD800, 0xDBFF, 0xDC00, 0xDFFF, 0x110000, 0x1FFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF};
    for (u32 i = 0; i < ArrayCount(invalidCodepoints); i += 1)
    {
        memset(encoded, 0, sizeof(encoded));
        ExpectEq(utf8Encode(invalidCodepoints[i], encoded), 3);
        Expect(memcmp(encoded, "\xEF\xBF\xBD", 3) == 0);
    }
}

// NOTE: Every codepoint survives encode then decode, with the length set by its range.
Test(Utf8RoundTripAll)
{
    u32 failureCount = 0;
    for (u32 codepoint = 0; codepoint <= 0x10FFFF; codepoint += 1)
    {
        if (codepoint >= 0xD800 && codepoint <= 0xDFFF)
        {
            continue;
        }
        u32 encodedSize = 4;
        if (codepoint < 0x80)
        {
            encodedSize = 1;
        }
        else if (codepoint < 0x800)
        {
            encodedSize = 2;
        }
        else if (codepoint < 0x10000)
        {
            encodedSize = 3;
        }
        u8 encoded[UTF8_MAX_BYTES] = {0};
        Str8 text =
        {
            .data = encoded,
            .size = utf8Encode(codepoint, encoded),
        };
        uptr offset = 0;
        u32 decoded = utf8Decode(text, &offset);
        if (text.size != encodedSize || decoded != codepoint || offset != encodedSize)
        {
            failureCount += 1;
        }
    }
    ExpectEq(failureCount, 0);
}

// NOTE: Decodes s and checks every step: it moves forward and stays inside s, and a character it returns is spelled
// exactly as utf8Encode spells it, so no overlong or other non-canonical form gets through. Returns 1 when all hold.
static b32 testIsUtf8Canonical(Str8 text)
{
    uptr offset = 0;
    while (offset < text.size)
    {
        uptr startOffset = offset;
        u32 codepoint = utf8Decode(text, &offset);
        if (offset <= startOffset || offset > text.size)
        {
            return 0;
        }
        u8 encoded[UTF8_MAX_BYTES] = {0};
        u32 encodedSize = utf8Encode(codepoint, encoded);
        b32 isSame = offset - startOffset == encodedSize && memcmp(encoded, text.data + startOffset, encodedSize) == 0;
        // NOTE: A U+FFFD that stands for broken bytes is the only character not spelled by its own bytes.
        if (!isSame && codepoint != UTF8_REPLACEMENT)
        {
            return 0;
        }
    }
    return 1;
}

// NOTE: Every string of up to 3 bytes. Then 4-byte strings with a 4-byte lead (F0..F4) and every second and third
// byte; the fourth byte takes only the edges of each byte class, since only its class matters there. (All of them
// would be 84M decodes, seconds in a debug build.)
Test(Utf8DecodeAllShortStrings)
{
    u8 bytes[4] = {0};
    Str8 text =
    {
        .data = bytes,
    };
    u32 failureCount = 0;
    for (u32 firstByte = 0; firstByte < 256; firstByte += 1)
    {
        bytes[0] = (u8)firstByte;
        text.size = 1;
        failureCount += !testIsUtf8Canonical(text);
        for (u32 secondByte = 0; secondByte < 256; secondByte += 1)
        {
            bytes[1] = (u8)secondByte;
            text.size = 2;
            failureCount += !testIsUtf8Canonical(text);
            for (u32 thirdByte = 0; thirdByte < 256; thirdByte += 1)
            {
                bytes[2] = (u8)thirdByte;
                text.size = 3;
                failureCount += !testIsUtf8Canonical(text);
            }
        }
    }

    static const u8 edges[] = {0x00, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF, 0xC0, 0xFF};
    text.size = 4;
    for (u32 firstByte = 0xF0; firstByte <= 0xF4; firstByte += 1)
    {
        bytes[0] = (u8)firstByte;
        for (u32 secondByte = 0; secondByte < 256; secondByte += 1)
        {
            bytes[1] = (u8)secondByte;
            for (u32 thirdByte = 0; thirdByte < 256; thirdByte += 1)
            {
                bytes[2] = (u8)thirdByte;
                for (u32 edgeIndex = 0; edgeIndex < ArrayCount(edges); edgeIndex += 1)
                {
                    bytes[3] = edges[edgeIndex];
                    failureCount += !testIsUtf8Canonical(text);
                }
            }
        }
    }
    ExpectEq(failureCount, 0);
}

#undef R

Test(Utf8Str32Conversions)
{
    static u8 memory[1024];
    MemoryStack stack = mmStackCreate(memory, sizeof(memory));
    Str8 text = Str8Lit("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80");
    Str32 characters = utf8ToStr32(&stack, text);
    Require(characters.size == 4);
    ExpectEq(characters.data[0], 'a');
    ExpectEq(characters.data[1], 0xE9);
    ExpectEq(characters.data[2], 0x20AC);
    ExpectEq(characters.data[3], 0x1F600);
    // NOTE: Str32Lit gives the same characters (the source is compiled as UTF-8).
    Str32 literal = Str32Lit("aé€😀");
    Expect(literal.size == characters.size && memcmp(literal.data, characters.data, characters.size * sizeof(u32)) == 0);
    Str8 roundTrip = utf8FromStr32(&stack, characters);
    Expect(roundTrip.size == text.size && memcmp(roundTrip.data, text.data, text.size) == 0);
    // NOTE: Broken UTF-8 comes back as U+FFFD.
    Str32 broken = utf8ToStr32(&stack, Str8Lit("a\x80"));
    Require(broken.size == 2);
    ExpectEq(broken.data[1], UTF8_REPLACEMENT);
    // NOTE: A full stack gives size 0.
    MemoryStack tinyStack = mmStackCreate(memory, 2);
    ExpectEq(utf8ToStr32(&tinyStack, text).size, 0);
}

Test(Utf8TextForLog)
{
    Utf8Text text = utf8Text(Str32Lit("aé😀"));
    ExpectEq(strcmp(text.data, "a\xC3\xA9\xF0\x9F\x98\x80"), 0);
    // NOTE: Too long: cut before the character that doesn't fit, leaving room for the NUL.
    static u32 euros[UTF8_TEXT_MAX];
    for (u32 i = 0; i < UTF8_TEXT_MAX; i += 1)
    {
        euros[i] = 0x20AC;
    }
    Str32 tooLong =
    {
        .data = euros,
        .size = UTF8_TEXT_MAX,
    };
    Utf8Text cutText = utf8Text(tooLong);
    uptr fittingCount = (UTF8_TEXT_MAX - 1) / 3;
    ExpectEq(strlen(cutText.data), fittingCount * 3);
}
