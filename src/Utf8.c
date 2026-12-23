#include "Utf8.h"

#include <string.h>

u32 utf8Decode(Str8 s, uptr* at)
{
    Assert(*at < s.size);
    u8 first = s.data[*at];
    *at += 1;
    if (first < 0x80)
    {
        return first;
    }

    // NOTE: The lead byte gives the length and the range of the second byte (Unicode table 3-7). The narrowed ranges
    // after E0, ED, F0 and F4 are what rule out overlong forms, surrogates and values past U+10FFFF.
    u32 length = 0;
    u32 codepoint = 0;
    u8 low = 0x80;
    u8 high = 0xBF;
    if (first >= 0xC2 && first <= 0xDF)
    {
        length = 2;
        codepoint = first & 0x1F;
    }
    else if (first >= 0xE0 && first <= 0xEF)
    {
        length = 3;
        codepoint = first & 0x0F;
        if (first == 0xE0)
        {
            low = 0xA0;
        }
        else if (first == 0xED)
        {
            high = 0x9F;
        }
    }
    else if (first >= 0xF0 && first <= 0xF4)
    {
        length = 4;
        codepoint = first & 0x07;
        if (first == 0xF0)
        {
            low = 0x90;
        }
        else if (first == 0xF4)
        {
            high = 0x8F;
        }
    }
    else
    {
        // NOTE: A stray continuation byte (80..BF), a lead of an overlong form (C0, C1), or past U+10FFFF (F5..FF).
        return UTF8_REPLACEMENT;
    }

    for (u32 i = 1; i < length; i += 1)
    {
        if (*at == s.size)
        {
            return UTF8_REPLACEMENT;
        }
        u8 next = s.data[*at];
        if (next < low || next > high)
        {
            // NOTE: The bytes so far are one U+FFFD; this one starts the next character.
            return UTF8_REPLACEMENT;
        }
        codepoint = (codepoint << 6) | (next & 0x3F);
        *at += 1;
        low = 0x80;
        high = 0xBF;
    }
    return codepoint;
}

u32 utf8Encode(u32 codepoint, u8 out[UTF8_MAX_BYTES])
{
    b32 surrogate = codepoint >= 0xD800 && codepoint <= 0xDFFF;
    if (surrogate || codepoint > 0x10FFFF)
    {
        codepoint = UTF8_REPLACEMENT;
    }
    if (codepoint < 0x80)
    {
        out[0] = (u8)codepoint;
        return 1;
    }
    if (codepoint < 0x800)
    {
        out[0] = (u8)(0xC0 | (codepoint >> 6));
        out[1] = (u8)(0x80 | (codepoint & 0x3F));
        return 2;
    }
    if (codepoint < 0x10000)
    {
        out[0] = (u8)(0xE0 | (codepoint >> 12));
        out[1] = (u8)(0x80 | ((codepoint >> 6) & 0x3F));
        out[2] = (u8)(0x80 | (codepoint & 0x3F));
        return 3;
    }
    out[0] = (u8)(0xF0 | (codepoint >> 18));
    out[1] = (u8)(0x80 | ((codepoint >> 12) & 0x3F));
    out[2] = (u8)(0x80 | ((codepoint >> 6) & 0x3F));
    out[3] = (u8)(0x80 | (codepoint & 0x3F));
    return 4;
}

Str32 utf8ToStr32(MemoryStack* stack, Str8 s)
{
    Str32 result = {0};
    uptr count = 0;
    uptr at = 0;
    while (at < s.size)
    {
        utf8Decode(s, &at);
        count += 1;
    }
    result.data = mmStackPushAligned(stack, count * sizeof(u32), _Alignof(u32));
    if (!result.data)
    {
        return result;
    }
    at = 0;
    while (at < s.size)
    {
        result.data[result.size] = utf8Decode(s, &at);
        result.size += 1;
    }
    return result;
}

uptr utf8GetEncodedSize(Str32 s)
{
    uptr size = 0;
    for (uptr i = 0; i < s.size; i += 1)
    {
        u8 bytes[UTF8_MAX_BYTES];
        size += utf8Encode(s.data[i], bytes);
    }
    return size;
}

Str8 utf8FromStr32(MemoryStack* stack, Str32 s)
{
    Str8 result = {0};
    result.data = mmStackPushAligned(stack, utf8GetEncodedSize(s), 1);
    if (!result.data)
    {
        return result;
    }
    for (uptr i = 0; i < s.size; i += 1)
    {
        result.size += utf8Encode(s.data[i], result.data + result.size);
    }
    return result;
}

uptr utf8EncodeTruncated(u8* buffer, uptr capacity, Str32 s)
{
    uptr size = 0;
    for (uptr i = 0; i < s.size; i += 1)
    {
        u8 bytes[UTF8_MAX_BYTES];
        u32 count = utf8Encode(s.data[i], bytes);
        if (size + count > capacity)
        {
            break;
        }
        memcpy(buffer + size, bytes, count);
        size += count;
    }
    return size;
}

Utf8Text utf8Text(Str32 s)
{
    Utf8Text result = {0};
    // NOTE: The last byte stays 0.
    utf8EncodeTruncated((u8*)result.data, UTF8_TEXT_MAX - 1, s);
    return result;
}
