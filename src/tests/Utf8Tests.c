// UTF-8 decoding and encoding (Utf8.c).

// NOTE: Decodes all of bytes into out and returns the character count.
static u32 testUtf8DecodeAll(const char* bytes, uptr size, u32* out, u32 outCount)
{
    Str8 s =
    {
        .data = (u8*)bytes,
        .size = size,
    };
    uptr at = 0;
    u32 count = 0;
    while (at < s.size && count < outCount)
    {
        out[count] = utf8Decode(s, &at);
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
        Str8 s =
        {
            .data = bytes,
            .size = size,
        };
        uptr at = 0;
        ExpectEq(utf8Decode(s, &at), UTF8_REPLACEMENT);
        ExpectEq(at, size);
    }

    // NOTE: Decoding starts at *at, not at 0, and from the middle of a character every continuation byte is U+FFFD.
    Str8 s =
    {
        .data = bytes,
        .size = 4,
    };
    uptr at = 1;
    ExpectEq(utf8Decode(s, &at), UTF8_REPLACEMENT);
    ExpectEq(at, 2);
    ExpectEq(utf8Decode(s, &at), UTF8_REPLACEMENT);
    ExpectEq(at, 3);
    ExpectEq(utf8Decode(s, &at), UTF8_REPLACEMENT);
    ExpectEq(at, 4);
    at = 0;
    ExpectEq(utf8Decode(s, &at), 0x1F600);
    ExpectEq(at, 4);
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
    u8 out[UTF8_MAX_BYTES] = {0};
    ExpectEq(utf8Encode('A', out), 1);
    ExpectEq(out[0], 'A');
    ExpectEq(utf8Encode(0x20AC, out), 3);
    Expect(memcmp(out, "\xE2\x82\xAC", 3) == 0);
    ExpectEq(utf8Encode(0x10FFFF, out), 4);
    Expect(memcmp(out, "\xF4\x8F\xBF\xBF", 4) == 0);

    // NOTE: Both sides of every length change.
    ExpectEq(utf8Encode(0, out), 1);
    ExpectEq(out[0], 0);
    ExpectEq(utf8Encode(0x7F, out), 1);
    ExpectEq(out[0], 0x7F);
    ExpectEq(utf8Encode(0x80, out), 2);
    Expect(memcmp(out, "\xC2\x80", 2) == 0);
    ExpectEq(utf8Encode(0x7FF, out), 2);
    Expect(memcmp(out, "\xDF\xBF", 2) == 0);
    ExpectEq(utf8Encode(0x800, out), 3);
    Expect(memcmp(out, "\xE0\xA0\x80", 3) == 0);
    ExpectEq(utf8Encode(0xD7FF, out), 3);
    Expect(memcmp(out, "\xED\x9F\xBF", 3) == 0);
    ExpectEq(utf8Encode(0xE000, out), 3);
    Expect(memcmp(out, "\xEE\x80\x80", 3) == 0);
    ExpectEq(utf8Encode(0xFFFF, out), 3);
    Expect(memcmp(out, "\xEF\xBF\xBF", 3) == 0);
    ExpectEq(utf8Encode(0x10000, out), 4);
    Expect(memcmp(out, "\xF0\x90\x80\x80", 4) == 0);

    // NOTE: What has no UTF-8 form writes U+FFFD.
    u32 bad[] = {0xD800, 0xDBFF, 0xDC00, 0xDFFF, 0x110000, 0x1FFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF};
    for (u32 i = 0; i < ArrayCount(bad); i += 1)
    {
        memset(out, 0, sizeof(out));
        ExpectEq(utf8Encode(bad[i], out), 3);
        Expect(memcmp(out, "\xEF\xBF\xBD", 3) == 0);
    }
}

// NOTE: Every codepoint survives encode then decode, with the length set by its range.
Test(Utf8RoundTripAll)
{
    u32 failures = 0;
    for (u32 codepoint = 0; codepoint <= 0x10FFFF; codepoint += 1)
    {
        if (codepoint >= 0xD800 && codepoint <= 0xDFFF)
        {
            continue;
        }
        u32 length = 4;
        if (codepoint < 0x80)
        {
            length = 1;
        }
        else if (codepoint < 0x800)
        {
            length = 2;
        }
        else if (codepoint < 0x10000)
        {
            length = 3;
        }
        u8 out[UTF8_MAX_BYTES] = {0};
        Str8 s =
        {
            .data = out,
            .size = utf8Encode(codepoint, out),
        };
        uptr at = 0;
        u32 decoded = utf8Decode(s, &at);
        if (s.size != length || decoded != codepoint || at != length)
        {
            failures += 1;
        }
    }
    ExpectEq(failures, 0);
}

// NOTE: Decodes s and checks every step: it moves forward and stays inside s, and a character it returns is spelled
// exactly as utf8Encode spells it, so no overlong or other non-canonical form gets through. Returns 1 when all hold.
static b32 testUtf8Canonical(Str8 s)
{
    uptr at = 0;
    while (at < s.size)
    {
        uptr start = at;
        u32 codepoint = utf8Decode(s, &at);
        if (at <= start || at > s.size)
        {
            return 0;
        }
        u8 out[UTF8_MAX_BYTES] = {0};
        u32 length = utf8Encode(codepoint, out);
        b32 same = at - start == length && memcmp(out, s.data + start, length) == 0;
        // NOTE: A U+FFFD that stands for broken bytes is the only character not spelled by its own bytes.
        if (!same && codepoint != UTF8_REPLACEMENT)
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
    Str8 s =
    {
        .data = bytes,
    };
    u32 failures = 0;
    for (u32 a = 0; a < 256; a += 1)
    {
        bytes[0] = (u8)a;
        s.size = 1;
        failures += !testUtf8Canonical(s);
        for (u32 b = 0; b < 256; b += 1)
        {
            bytes[1] = (u8)b;
            s.size = 2;
            failures += !testUtf8Canonical(s);
            for (u32 c = 0; c < 256; c += 1)
            {
                bytes[2] = (u8)c;
                s.size = 3;
                failures += !testUtf8Canonical(s);
            }
        }
    }

    static const u8 edges[] = {0x00, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF, 0xC0, 0xFF};
    s.size = 4;
    for (u32 a = 0xF0; a <= 0xF4; a += 1)
    {
        bytes[0] = (u8)a;
        for (u32 b = 0; b < 256; b += 1)
        {
            bytes[1] = (u8)b;
            for (u32 c = 0; c < 256; c += 1)
            {
                bytes[2] = (u8)c;
                for (u32 d = 0; d < ArrayCount(edges); d += 1)
                {
                    bytes[3] = edges[d];
                    failures += !testUtf8Canonical(s);
                }
            }
        }
    }
    ExpectEq(failures, 0);
}

#undef R

Test(Utf8Str32Conversions)
{
    static u8 memory[1024];
    MemoryStack stack = mmStackCreate(memory, sizeof(memory));
    Str8 text = Str8Lit("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80");
    Str32 wide = utf8ToStr32(&stack, text);
    Require(wide.size == 4);
    ExpectEq(wide.data[0], 'a');
    ExpectEq(wide.data[1], 0xE9);
    ExpectEq(wide.data[2], 0x20AC);
    ExpectEq(wide.data[3], 0x1F600);
    // NOTE: Str32Lit gives the same characters (the source is compiled as UTF-8).
    Str32 literal = Str32Lit("aé€😀");
    Expect(literal.size == wide.size && memcmp(literal.data, wide.data, wide.size * sizeof(u32)) == 0);
    Str8 back = utf8FromStr32(&stack, wide);
    Expect(back.size == text.size && memcmp(back.data, text.data, text.size) == 0);
    // NOTE: Broken UTF-8 comes back as U+FFFD.
    Str32 broken = utf8ToStr32(&stack, Str8Lit("a\x80"));
    Require(broken.size == 2);
    ExpectEq(broken.data[1], UTF8_REPLACEMENT);
    // NOTE: A full stack gives size 0.
    MemoryStack tiny = mmStackCreate(memory, 2);
    ExpectEq(utf8ToStr32(&tiny, text).size, 0);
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
    Utf8Text cut = utf8Text(tooLong);
    uptr fits = (UTF8_TEXT_MAX - 1) / 3;
    ExpectEq(strlen(cut.data), fits * 3);
}
