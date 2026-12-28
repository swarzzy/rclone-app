#include "Json.h"
#include "Strings.h"
#include "Utf8.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <stb/stb_sprintf.h>

// NOTE: Bound recursion when skipping untrusted input.
#define JSON_MAX_DEPTH 128
// NOTE: As long as 18446744073709551615, the largest u64.
#define JSON_MAX_DECIMAL_DIGITS 20

void jsonFail(JsonReader* json)
{
    json->hasFailed = 1;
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

static b32 jsonAccept(JsonReader* json, u8 character)
{
    if (jsonPeek(json) != character)
    {
        return 0;
    }
    json->at += 1;
    return 1;
}

static void jsonExpect(JsonReader* json, u8 character)
{
    if (!jsonAccept(json, character))
    {
        jsonFail(json);
    }
}

char* jsonEscape(char* at, const u8* text, uptr size)
{
    static const char HEX_DIGITS[] = "0123456789abcdef";
    for (uptr i = 0; i < size; i += 1)
    {
        if (text[i] < 0x20)
        {
            memcpy(at, "\\u00", 4);
            at[4] = HEX_DIGITS[text[i] >> 4];
            at[5] = HEX_DIGITS[text[i] & 15];
            at += JSON_ESCAPED_MAX;
            continue;
        }
        if (text[i] == '\\' || text[i] == '"')
        {
            *at = '\\';
            at += 1;
        }
        *at = (char)text[i];
        at += 1;
    }
    return at;
}

static u32 jsonReadHex(JsonReader* json)
{
    u32 value = 0;
    for (u32 i = 0; i < 4; i += 1)
    {
        i32 digit = json->at < json->end ? str32GetHexDigitValue(*json->at) : -1;
        if (digit < 0)
        {
            jsonFail(json);
            return 0;
        }
        value = value * 16 + (u32)digit;
        json->at += 1;
    }
    return value;
}

static u32 jsonReadEscape(JsonReader* json)
{
    if (json->at == json->end)
    {
        jsonFail(json);
        return 0;
    }

    u8 escape = *json->at++;
    if (escape != 'u')
    {
        static const char escapes[] = "\"\\/bfnrt";
        static const char meanings[] = "\"\\/\b\f\n\r\t";
        const char* escapeEntry = escape ? strchr(escapes, escape) : 0;
        if (!escapeEntry)
        {
            jsonFail(json);
            return 0;
        }
        return (u8)meanings[escapeEntry - escapes];
    }

    u32 value = jsonReadHex(json);
    if (value < 0xD800 || value >= 0xE000)
    {
        return value;
    }
    if (value >= 0xDC00 || json->end - json->at < 6 || memcmp(json->at, "\\u", 2))
    {
        jsonFail(json);
        return 0;
    }

    json->at += 2;

    u32 lowSurrogate = jsonReadHex(json);
    if (lowSurrogate < 0xDC00 || lowSurrogate >= 0xE000)
    {
        jsonFail(json);
        return 0;
    }
    return 0x10000 + ((value - 0xD800) << 10) + lowSurrogate - 0xDC00;
}

// NOTE: Validate skipped strings and keys exactly like decoded values.
static uptr jsonReadText(JsonReader* json, u32* out)
{
    uptr length = 0;
    while (json->at < json->end && *json->at != '"')
    {
        u32 value = *json->at;
        if (value < 0x20)
        {
            jsonFail(json);
            break;
        }
        if (value >= 0x80)
        {
            Str8 remaining =
            {
                .data = (u8*)json->at,
                .size = (uptr)(json->end - json->at),
            };
            uptr size = 0;
            value = utf8Decode(remaining, &size);
            if (value == UTF8_REPLACEMENT && (size != 3 || memcmp(json->at, "\xef\xbf\xbd", 3)))
            {
                jsonFail(json);
                break;
            }
            json->at += size;
        }
        else
        {
            json->at += 1;
            if (value == '\\')
            {
                value = jsonReadEscape(json);
            }
        }
        if (out)
        {
            out[length] = value;
        }
        length += 1;
    }
    return length;
}

static Str8 jsonReadRawString(JsonReader* json)
{
    jsonExpect(json, '"');
    const u8* start = json->at;
    jsonReadText(json, 0);
    Str8 raw =
    {
        .data = (u8*)start,
        .size = (uptr)(json->at - start),
    };
    jsonExpect(json, '"');
    json->isAfterValue = 1;
    return raw;
}

Str32 jsonReadString(MemoryStack* stack, JsonReader* json)
{
    Str8 raw = jsonReadRawString(json);
    Str32 result = {0};
    if (!raw.size || json->hasFailed)
    {
        return result;
    }

    result.data = mmStackPushAligned(stack, raw.size * sizeof(u32), _Alignof(u32));
    if (!result.data)
    {
        json->hasAllocationError = 1;
        jsonFail(json);
        return result;
    }

    JsonReader text =
    {
        .at = raw.data,
        .end = raw.data + raw.size,
    };
    result.size = jsonReadText(&text, result.data);
    return result;
}

b32 jsonKeyIs(Str8 key, const char* name)
{
    uptr size = strlen(name);
    return key.size == size && memcmp(key.data, name, size) == 0;
}

static b32 jsonNext(JsonReader* json, u8 open, u8 close)
{
    if (!json->isAfterValue)
    {
        jsonExpect(json, open);
        json->depth += 1;
        if (json->depth > JSON_MAX_DEPTH)
        {
            jsonFail(json);
        }
    }
    else if (jsonAccept(json, ','))
    {
        json->isAfterValue = 0;
        return 1;
    }
    else if (jsonPeek(json) != close)
    {
        jsonFail(json);
    }

    if (jsonAccept(json, close))
    {
        json->depth -= 1;
        json->isAfterValue = 1;
        return 0;
    }
    return !json->hasFailed;
}

b32 jsonNextMember(JsonReader* json, Str8* key)
{
    if (!jsonNext(json, '{', '}'))
    {
        return 0;
    }
    *key = jsonReadRawString(json);
    jsonExpect(json, ':');
    json->isAfterValue = 0;
    return !json->hasFailed;
}

b32 jsonNextItem(JsonReader* json)
{
    return jsonNext(json, '[', ']');
}

static b32 jsonTake(JsonReader* json, u8 character)
{
    if (json->at == json->end || *json->at != character)
    {
        return 0;
    }
    json->at += 1;
    return 1;
}

static void jsonSkipDigits(JsonReader* json)
{
    const u8* start = json->at;
    while (json->at < json->end && isdigit(*json->at))
    {
        json->at += 1;
    }
    if (json->at == start)
    {
        jsonFail(json);
    }
}

static void jsonEndScalar(JsonReader* json)
{
    if (json->at < json->end && (!*json->at || !strchr(" \t\r\n,]}", *json->at)))
    {
        jsonFail(json);
    }
    json->isAfterValue = 1;
}

static void jsonSkipNumber(JsonReader* json)
{
    jsonTake(json, '-');
    if (!jsonTake(json, '0'))
    {
        jsonSkipDigits(json);
    }
    if (jsonTake(json, '.'))
    {
        jsonSkipDigits(json);
    }
    if (jsonTake(json, 'e') || jsonTake(json, 'E'))
    {
        if (!jsonTake(json, '-'))
        {
            jsonTake(json, '+');
        }
        jsonSkipDigits(json);
    }
    jsonEndScalar(json);
}

static void jsonReadLiteral(JsonReader* json, const char* word)
{
    uptr size = strlen(word);
    if ((uptr)(json->end - json->at) < size || memcmp(json->at, word, size))
    {
        jsonFail(json);
        return;
    }
    json->at += size;
    jsonEndScalar(json);
}

b32 jsonReadBool(JsonReader* json)
{
    b32 result = jsonPeek(json) == 't';
    jsonReadLiteral(json, result ? "true" : "false");
    return result && !json->hasFailed;
}

void jsonSkipValue(JsonReader* json)
{
    json->isAfterValue = 0;
    u8 first = jsonPeek(json);
    if (first == '"')
    {
        jsonReadRawString(json);
    }
    else if (first == '{')
    {
        Str8 key = {0};
        while (jsonNextMember(json, &key))
        {
            jsonSkipValue(json);
        }
    }
    else if (first == '[')
    {
        while (jsonNextItem(json))
        {
            jsonSkipValue(json);
        }
    }
    else if (first == 'n')
    {
        jsonReadLiteral(json, "null");
    }
    else if (first == 't' || first == 'f')
    {
        jsonReadBool(json);
    }
    else
    {
        jsonSkipNumber(json);
    }
}

// NOTE: An integer; anything else fails.
i64 jsonReadInteger(JsonReader* json)
{
    jsonPeek(json);
    b32 isNegative = jsonAccept(json, '-');
    const u8* start = json->at;
    // NOTE: Accumulate below zero so INT64_MIN fits. Check before multiplying.
    i64 limit = isNegative ? INT64_MIN : -INT64_MAX;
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
    if (json->at == start || (json->at - start > 1 && *start == '0'))
    {
        jsonFail(json);
    }
    jsonEndScalar(json);
    return isNegative ? result : -result;
}

f64 jsonReadNumber(JsonReader* json)
{
    jsonPeek(json);
    const u8* start = json->at;

    jsonSkipNumber(json);
    // NOTE: strtod needs a terminator. No number in use is near this long.
    char text[64] = {0};
    if (!json->hasFailed && (uptr)(json->at - start) >= sizeof(text))
    {
        jsonFail(json);
    }
    if (json->hasFailed)
    {
        return 0.0;
    }

    memcpy(text, start, (uptr)(json->at - start));
    return strtod(text, 0);
}

JsonField jsonMakeTextField(const char* name, Str32 value)
{
    JsonField field =
    {
        .name = name,
        .text = value,
    };
    return field;
}

JsonField jsonMakeNumberField(const char* name, u64 value)
{
    JsonField field =
    {
        .name = name,
        .number = value,
        .isNumber = 1,
    };
    return field;
}

Str8 jsonWriteObjectLine(MemoryStack* stack, const JsonField* fields, uptr count)
{
    // NOTE: A control character expands to six bytes. Every other codepoint fits in four.
    uptr size = 3; // NOTE: Braces and newline.
    for (uptr i = 0; i < count; i += 1)
    {
        const JsonField* field = &fields[i];
        size += 4 + JSON_ESCAPED_MAX * strlen(field->name); // NOTE: Comma, key quotes and colon.
        size += field->isNumber ? JSON_MAX_DECIMAL_DIGITS : 2 + JSON_ESCAPED_MAX * field->text.size;
    }

    Str8 line = {0};
    line.data = mmStackPushAligned(stack, size, 1);
    if (!line.data)
    {
        return line;
    }

    char* at = (char*)line.data;
    *at++ = '{';

    for (uptr i = 0; i < count; i += 1)
    {
        const JsonField* field = &fields[i];
        if (i)
        {
            *at++ = ',';
        }
        *at++ = '"';
        uptr nameSize = strlen(field->name);
        at = jsonEscape(at, (const u8*)field->name, nameSize);
        *at++ = '"';
        *at++ = ':';

        if (field->isNumber)
        {
            at += stbsp_snprintf(at, JSON_MAX_DECIMAL_DIGITS + 1, "%llu", (unsigned long long)field->number);
        }
        else
        {
            *at++ = '"';
            for (uptr j = 0; j < field->text.size; j += 1)
            {
                u8 bytes[UTF8_MAX_BYTES];
                u32 byteCount = utf8Encode(field->text.data[j], bytes);
                at = jsonEscape(at, bytes, byteCount);
            }
            *at++ = '"';
        }
    }

    *at++ = '}';
    *at++ = '\n';
    line.size = (uptr)(at - (char*)line.data);
    return line;
}

static JsonField* jsonFindField(JsonField* fields, uptr count, Str8 key)
{
    for (uptr i = 0; i < count; i += 1)
    {
        if (jsonKeyIs(key, fields[i].name))
        {
            return &fields[i];
        }
    }
    return 0;
}

b32 jsonReadObjectLine(MemoryStack* stack, Str8 line, JsonField* fields, uptr count)
{
    Assert(count <= 64); // NOTE: One bit each in foundFields.
    JsonReader json =
    {
        .at = line.data,
        .end = line.data + line.size,
    };
    u64 foundFields = 0;
    uptr foundCount = 0;
    Str8 key = {0};
    while (jsonNextMember(&json, &key))
    {
        JsonField* field = jsonFindField(fields, count, key);
        if (!field)
        {
            jsonSkipValue(&json);
            continue;
        }

        if (field->isNumber)
        {
            i64 number = jsonReadInteger(&json);
            if (number < 0)
            {
                jsonFail(&json);
            }
            field->number = (u64)number;
        }
        else
        {
            field->text = jsonReadString(stack, &json);
        }

        u64 fieldBit = 1ull << (field - fields);
        foundCount += !(foundFields & fieldBit);
        foundFields |= fieldBit;
    }

    jsonPeek(&json);
    return !json.hasFailed && json.at == json.end && foundCount == count;
}
