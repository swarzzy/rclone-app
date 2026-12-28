#include "Utf8.h"

u32 utf8Decode(Str8 text, uptr* offset)
{
    Assert(*offset < text.size);
    u8 firstByte = text.data[*offset];
    *offset += 1;
    if (firstByte < 0x80)
    {
        return firstByte;
    }

    // NOTE: The lead byte gives the length and the range of the second byte (Unicode table 3-7). The narrowed ranges
    // after E0, ED, F0 and F4 are what rule out overlong forms, surrogates and values past U+10FFFF.
    u32 length = 0;
    u32 codepoint = 0;
    u8 minNextByte = 0x80;
    u8 maxNextByte = 0xBF;
    if (firstByte >= 0xC2 && firstByte <= 0xDF)
    {
        length = 2;
        codepoint = firstByte & 0x1F;
    }
    else if (firstByte >= 0xE0 && firstByte <= 0xEF)
    {
        length = 3;
        codepoint = firstByte & 0x0F;
        if (firstByte == 0xE0)
        {
            minNextByte = 0xA0;
        }
        else if (firstByte == 0xED)
        {
            maxNextByte = 0x9F;
        }
    }
    else if (firstByte >= 0xF0 && firstByte <= 0xF4)
    {
        length = 4;
        codepoint = firstByte & 0x07;
        if (firstByte == 0xF0)
        {
            minNextByte = 0x90;
        }
        else if (firstByte == 0xF4)
        {
            maxNextByte = 0x8F;
        }
    }
    else
    {
        // NOTE: A stray continuation byte (80..BF), a lead of an overlong form (C0, C1), or past U+10FFFF (F5..FF).
        return UTF8_REPLACEMENT;
    }

    for (u32 i = 1; i < length; i += 1)
    {
        if (*offset == text.size)
        {
            return UTF8_REPLACEMENT;
        }
        u8 nextByte = text.data[*offset];
        if (nextByte < minNextByte || nextByte > maxNextByte)
        {
            // NOTE: The bytes so far are one U+FFFD; this one starts the next character.
            return UTF8_REPLACEMENT;
        }
        codepoint = (codepoint << 6) | (nextByte & 0x3F);
        *offset += 1;
        minNextByte = 0x80;
        maxNextByte = 0xBF;
    }
    return codepoint;
}

u32 utf8Encode(u32 codepoint, u8 out[UTF8_MAX_BYTES])
{
    b32 isSurrogate = codepoint >= 0xD800 && codepoint <= 0xDFFF;
    if (isSurrogate || codepoint > 0x10FFFF)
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

Str32 utf8ToStr32(MemoryStack* stack, Str8 text)
{
    Str32 result = {0};
    uptr count = 0;
    uptr offset = 0;
    while (offset < text.size)
    {
        utf8Decode(text, &offset);
        count += 1;
    }

    result.data = mmStackPushAligned(stack, count * sizeof(u32), _Alignof(u32));
    if (!result.data)
    {
        return result;
    }

    offset = 0;
    while (offset < text.size)
    {
        result.data[result.size] = utf8Decode(text, &offset);
        result.size += 1;
    }
    return result;
}

Str8 utf8FromStr32(MemoryStack* stack, Str32 text)
{
    Str8 result = {0};
    uptr size = 0;
    for (uptr i = 0; i < text.size; i += 1)
    {
        u8 bytes[UTF8_MAX_BYTES];
        size += utf8Encode(text.data[i], bytes);
    }

    result.data = mmStackPushAligned(stack, size, 1);
    if (!result.data)
    {
        return result;
    }

    for (uptr i = 0; i < text.size; i += 1)
    {
        result.size += utf8Encode(text.data[i], result.data + result.size);
    }
    return result;
}

Utf8Text utf8Text(Str32 text)
{
    Utf8Text result = {0};
    uptr size = 0;
    for (uptr i = 0; i < text.size; i += 1)
    {
        u8 bytes[UTF8_MAX_BYTES];
        u32 count = utf8Encode(text.data[i], bytes);
        // NOTE: The last byte stays 0.
        if (size + count >= UTF8_TEXT_MAX)
        {
            break;
        }
        for (u32 j = 0; j < count; j += 1)
        {
            result.data[size] = (char)bytes[j];
            size += 1;
        }
    }
    return result;
}
