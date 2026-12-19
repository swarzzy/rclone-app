#include "Json.h"
#include "Strings.h"
#include "Utf8.h"

#include <ctype.h>
#include <string.h>

void jsonFail(JsonReader* json)
{
    json->failed = 1;
    json->at = json->end;
}

// NOTE: The next character past whitespace, 0 at the end.
u8 jsonPeek(JsonReader* json)
{
    while (json->at < json->end && (*json->at == ' ' || *json->at == '\t' || *json->at == '\n' || *json->at == '\r'))
    {
        json->at += 1;
    }
    if (json->at == json->end)
    {
        return 0;
    }
    return *json->at;
}

static b32 jsonAccept(JsonReader* json, u8 c)
{
    if (jsonPeek(json) != c)
    {
        return 0;
    }
    json->at += 1;
    return 1;
}

static void jsonExpect(JsonReader* json, u8 c)
{
    if (!jsonAccept(json, c))
    {
        jsonFail(json);
    }
}

// NOTE: A string's bytes between the quotes, escapes left in. A '\' is always followed by a byte of the string.
static Str8 jsonRawString(JsonReader* json)
{
    Str8 result = {0};
    if (!jsonAccept(json, '"'))
    {
        jsonFail(json);
        return result;
    }
    const u8* start = json->at;
    while (json->at < json->end && *json->at != '"')
    {
        if (*json->at == '\\' && json->at + 1 < json->end)
        {
            json->at += 1;
        }
        json->at += 1;
    }
    if (json->at == json->end)
    {
        jsonFail(json);
        return result;
    }
    result.data = (u8*)start;
    result.size = (uptr)(json->at - start);
    json->at += 1;
    return result;
}

b32 jsonKeyIs(Str8 key, const char* name)
{
    uptr size = strlen(name);
    return key.size == size && memcmp(key.data, name, size) == 0;
}

// NOTE: Steps through an object's members. First call with the reader at '{', then after each member's value, which
// the caller reads or skips. Returns 0 past the closing '}', or on bad JSON.
b32 jsonNextMember(JsonReader* json, Str8* key)
{
    if (jsonAccept(json, '{'))
    {
        if (jsonAccept(json, '}'))
        {
            return 0;
        }
    }
    else if (!jsonAccept(json, ','))
    {
        jsonExpect(json, '}');
        return 0;
    }
    *key = jsonRawString(json);
    jsonExpect(json, ':');
    return !json->failed;
}

// NOTE: The same for an array's items, from '['.
b32 jsonNextItem(JsonReader* json)
{
    if (jsonAccept(json, '['))
    {
        if (jsonAccept(json, ']'))
        {
            return 0;
        }
    }
    else if (!jsonAccept(json, ','))
    {
        jsonExpect(json, ']');
        return 0;
    }
    return !json->failed;
}

void jsonSkipValue(JsonReader* json)
{
    u8 c = jsonPeek(json);
    if (c == '"')
    {
        jsonRawString(json);
    }
    else if (c == '{')
    {
        Str8 key = {0};
        while (jsonNextMember(json, &key))
        {
            jsonSkipValue(json);
        }
    }
    else if (c == '[')
    {
        while (jsonNextItem(json))
        {
            jsonSkipValue(json);
        }
    }
    else if (c == '-' || isdigit(c))
    {
        // NOTE: Skipped numbers can have a fraction and a signed exponent.
        while (json->at < json->end)
        {
            c = *json->at;
            if (!isdigit(c) && c != '-' && c != '+' && c != '.' && c != 'e' && c != 'E')
            {
                break;
            }
            json->at += 1;
        }
    }
    else
    {
        const u8* start = json->at;
        while (json->at < json->end && isalnum(*json->at))
        {
            json->at += 1;
        }
        Str8 word =
        {
            .data = (u8*)start,
            .size = (uptr)(json->at - start),
        };
        if (!jsonKeyIs(word, "true") && !jsonKeyIs(word, "false") && !jsonKeyIs(word, "null"))
        {
            jsonFail(json);
        }
    }
}

b32 jsonBool(JsonReader* json)
{
    jsonPeek(json);
    b32 result = json->end - json->at >= 4 && memcmp(json->at, "true", 4) == 0;
    jsonSkipValue(json);
    return result && !json->failed;
}

// NOTE: An integer; anything else fails.
i64 jsonInteger(JsonReader* json)
{
    jsonPeek(json);
    b32 negative = jsonAccept(json, '-');
    const u8* start = json->at;
    // NOTE: Accumulate below zero so INT64_MIN fits. Check before multiplying.
    i64 limit = negative ? INT64_MIN : -INT64_MAX;
    i64 result = 0;
    while (json->at < json->end && *json->at >= '0' && *json->at <= '9')
    {
        i64 digit = *json->at - '0';
        if (result < (limit + digit) / 10)
        {
            jsonFail(json);
            return 0;
        }
        result = result * 10 - digit;
        json->at += 1;
    }
    if (json->at == start)
    {
        jsonFail(json);
    }
    return negative ? result : -result;
}

static u32 jsonHex4(Str8 raw, uptr at)
{
    u32 result = 0;
    for (uptr i = at; i < at + 4; i += 1)
    {
        i32 digit = i < raw.size ? str32HexDigit(raw.data[i]) : -1;
        if (digit < 0)
        {
            return 0xFFFFFFFF;
        }
        result = result * 16 + (u32)digit;
    }
    return result;
}

// NOTE: The raw byte count bounds the decoded codepoint count. Go writes <, > and & as \u escapes.
Str32 jsonString(MemoryStack* stack, JsonReader* json)
{
    Str8 raw = jsonRawString(json);
    Str32 result = {0};
    if (!raw.size)
    {
        return result;
    }
    u32* out = mmStackPushAligned(stack, raw.size * sizeof(u32), _Alignof(u32));
    if (!out)
    {
        jsonFail(json);
        return result;
    }
    uptr size = 0;
    for (uptr at = 0; at < raw.size;)
    {
        if (raw.data[at] != '\\')
        {
            out[size] = utf8Decode(raw, &at);
            size += 1;
            continue;
        }
        at += 1;
        u8 escape = raw.data[at];
        at += 1;
        // NOTE: The one-character escapes, and what each stands for.
        static const char escapes[] = "\"\\/bfnrt";
        static const char meanings[] = "\"\\/\b\f\n\r\t";
        const char* found = escape ? strchr(escapes, escape) : 0;
        if (found)
        {
            out[size] = (u8)meanings[found - escapes];
            size += 1;
            continue;
        }
        u32 codepoint = escape == 'u' ? jsonHex4(raw, at) : 0xFFFFFFFF;
        if (codepoint == 0xFFFFFFFF)
        {
            jsonFail(json);
            return result;
        }
        at += 4;
        if (codepoint >= 0xD800 && codepoint < 0xDC00 &&
            at + 1 < raw.size && raw.data[at] == '\\' && raw.data[at + 1] == 'u')
        {
            u32 low = jsonHex4(raw, at + 2);
            if (low >= 0xDC00 && low < 0xE000)
            {
                codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
                at += 6;
            }
        }
        out[size] = codepoint >= 0xD800 && codepoint < 0xE000 ? UTF8_REPLACEMENT : codepoint;
        size += 1;
    }
    result.data = out;
    result.size = size;
    return result;
}
