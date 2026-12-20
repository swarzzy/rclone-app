// The JSON reader (Json.c).

static JsonReader testJson(const char* text)
{
    JsonReader json =
    {
        .at = (const u8*)text,
        .end = (const u8*)text + strlen(text),
    };
    return json;
}

Test(JsonPeekAcceptExpect)
{
    JsonReader json = testJson(" \t\r\n[ \t] \r\n");
    const u8* start = json.at;
    ExpectEq(jsonPeek(&json), '[');
    ExpectEq(json.at - start, 4);
    Expect(!jsonAccept(&json, '{'));
    Expect(!json.failed);
    ExpectEq(jsonPeek(&json), '[');
    Expect(jsonAccept(&json, '['));
    jsonExpect(&json, ']');
    ExpectEq(jsonPeek(&json), 0);
    Expect(!jsonAccept(&json, ','));
    Expect(!json.failed && json.at == json.end);
}

Test(JsonFailureStopsIteration)
{
    JsonReader json = testJson(", \"more\": [1, 2]}");
    jsonExpect(&json, ':');
    Expect(json.failed && json.at == json.end);
    Str8 key = {0};
    Expect(!jsonNextMember(&json, &key));
    Expect(!jsonNextItem(&json));
    ExpectEq(jsonPeek(&json), 0);
    Expect(json.failed && json.at == json.end);
}

Test(JsonEmptyContainers)
{
    JsonReader json = testJson("[ { \t}, [\n] ]");
    Str8 key = {0};
    Require(jsonNextItem(&json));
    Expect(!jsonNextMember(&json, &key));
    Require(jsonNextItem(&json));
    Expect(!jsonNextItem(&json));
    Expect(!jsonNextItem(&json));
    Expect(!json.failed && json.at == json.end);
}

Test(JsonMemberOrder)
{
    JsonReader json = testJson("[{\"a\":1, \"ab\":2}, { \"ab\" : 2, \"a\" : 1 }]");
    for (u32 i = 0; i < 2; i += 1)
    {
        Require(jsonNextItem(&json));
        Str8 key = {0};
        i64 a = 0;
        i64 ab = 0;
        while (jsonNextMember(&json, &key))
        {
            if (jsonKeyIs(key, "a"))
            {
                a = jsonInteger(&json);
            }
            else
            {
                Expect(jsonKeyIs(key, "ab"));
                ab = jsonInteger(&json);
            }
        }
        ExpectEq(a, 1);
        ExpectEq(ab, 2);
    }
    Expect(!jsonNextItem(&json));
    Expect(!json.failed && json.at == json.end);
}

Test(JsonRawKeys)
{
    // NOTE: Field names are compared in place, with escapes still in the reply.
    JsonReader json = testJson("{\"A\\\"\\u0062\":0, \"\":1}");
    Str8 key = {0};
    Require(jsonNextMember(&json, &key));
    Expect(jsonKeyIs(key, "A\\\"\\u0062"));
    Expect(!jsonKeyIs(key, "a\\\"\\u0062"));
    Expect(!jsonKeyIs(key, "A\"b"));
    jsonSkipValue(&json);
    Require(jsonNextMember(&json, &key));
    Expect(jsonKeyIs(key, ""));
    jsonSkipValue(&json);
    Expect(!jsonNextMember(&json, &key));
    Expect(!json.failed && json.at == json.end);
}

Test(JsonSkipValues)
{
    // NOTE: The comma belongs to the caller.
    const char* values[] =
    {
        " 0,", "-23,", "0.125,", "-1.2e-3,", "5E+12,", "true,", "false,", "null,",
        "\"a\\\"],}[\\\\\",", "{},", "[],",
    };
    for (uptr i = 0; i < ArrayCount(values); i += 1)
    {
        JsonReader json = testJson(values[i]);
        jsonSkipValue(&json);
        Expect(!json.failed);
        ExpectEq(jsonPeek(&json), ',');
    }
}

Test(JsonSkipNested)
{
    // NOTE: The unmatched brackets inside the string must not end any of the arrays.
    JsonReader json = testJson("{\"skip\":[[[[[[[[{\"more\":[[[[[[[["
                               "\"a\\\" ]]}\", null"
                               "]]]]]]]]}]]]]]]]], \"keep\":7}");
    Str8 key = {0};
    Require(jsonNextMember(&json, &key));
    jsonSkipValue(&json);
    Require(jsonNextMember(&json, &key));
    Expect(jsonKeyIs(key, "keep"));
    ExpectEq(jsonInteger(&json), 7);
    Expect(!jsonNextMember(&json, &key));
    Expect(!json.failed && json.at == json.end);
}

Test(JsonBool)
{
    JsonReader json = testJson("[ \ntrue, false ]");
    Require(jsonNextItem(&json));
    Expect(jsonBool(&json));
    Require(jsonNextItem(&json));
    Expect(!jsonBool(&json));
    Expect(!jsonNextItem(&json));
    Expect(!json.failed && json.at == json.end);
}

Test(JsonBadBool)
{
    JsonReader json = testJson("trueish, false");
    Expect(!jsonBool(&json));
    Expect(json.failed && json.at == json.end);

    json = testJson("fals");
    Expect(!jsonBool(&json));
    Expect(json.failed && json.at == json.end);
}

Test(JsonInteger)
{
    JsonReader json = testJson(" 0, -17, 5368709120, 9223372036854775807, -9223372036854775808");
    ExpectEq(jsonInteger(&json), 0);
    jsonExpect(&json, ',');
    ExpectEq(jsonInteger(&json), -17);
    jsonExpect(&json, ',');
    ExpectEq(jsonInteger(&json), 5368709120ll);
    jsonExpect(&json, ',');
    ExpectEq(jsonInteger(&json), INT64_MAX);
    jsonExpect(&json, ',');
    ExpectEq(jsonInteger(&json), INT64_MIN);
    Expect(!json.failed && json.at == json.end);
}

Test(JsonBadInteger)
{
    const char* bad[] = {"01", "-01", "1.5", "1e2", "-, 1", "null", "9223372036854775808, 1", "-9223372036854775809", "18446744073709551616"};
    for (uptr i = 0; i < ArrayCount(bad); i += 1)
    {
        JsonReader json = testJson(bad[i]);
        jsonInteger(&json);
        Expect(json.failed && json.at == json.end);
    }
}

static b32 testJsonString(const char* text, Str32 expected)
{
    u32 memory[64];
    MemoryStack stack = mmStackCreate(memory, sizeof(memory));
    JsonReader json = testJson(text);
    Str32 value = jsonString(&stack, &json);
    return !json.failed && json.at == json.end && str32Equals(value, expected);
}

Test(JsonStringUtf8)
{
    Expect(testJsonString(" \"plain text\"", Str32Lit("plain text")));
    Expect(testJsonString("\"a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z\"", Str32Lit("a\u00e9\u20ac\U0001f600z")));
}

Test(JsonStringEscapes)
{
    Expect(testJsonString("\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"", Str32Lit("\"\\/\b\f\n\r\t")));
    // NOTE: A decoded NUL must not cut the string short.
    Expect(testJsonString("\"\\u0026\\u0000\\u00Fc\\u20ac\"", Str32Lit("&\0\u00fc\u20ac")));
}

Test(JsonStringSurrogates)
{
    Expect(testJsonString("\"\\uD800\\uDC00\\ud83d\\ude00\\uDBFF\\uDFFF\"", Str32Lit("\U00010000\U0001f600\U0010ffff")));
    Expect(testJsonString("\"\xef\xbf\xbd\"", Str32Lit("\ufffd")));
}

Test(JsonEscape)
{
    Str8 input = Str8Lit("\0\n\t\x1f\\\"/\xc3\xa9");
    char buffer[128];
    buffer[0] = '"';
    char* end = jsonEscape(buffer + 1, input.data, input.size);
    *end = '"';
    end[1] = 0;
    Expect(testJsonString(buffer, Str32Lit("\0\n\t\x1f\\\"/\u00e9")));
}

Test(JsonStringStackFull)
{
    // NOTE: An empty string needs no space. The next one must fail even though it also returns size 0.
    MemoryStack stack = {0};
    JsonReader json = testJson("[\"\", \"x\", 1]");
    Require(jsonNextItem(&json));
    ExpectEq(jsonString(&stack, &json).size, 0);
    Expect(!json.failed);
    Require(jsonNextItem(&json));
    ExpectEq(jsonString(&stack, &json).size, 0);
    Expect(json.failed && json.at == json.end);
    Expect(!jsonNextItem(&json));
}

Test(JsonBadEscapes)
{
    const char* bad[] = {"\"a\\x\", 1", "\"\\u00g0\"", "\"\\u123\"", "\"\\ud800\\uZZZZ\""};
    for (uptr i = 0; i < ArrayCount(bad); i += 1)
    {
        u32 memory[32];
        MemoryStack stack = mmStackCreate(memory, sizeof(memory));
        JsonReader json = testJson(bad[i]);
        ExpectEq(jsonString(&stack, &json).size, 0);
        Expect(json.failed && json.at == json.end);
    }
}

Test(JsonBadContainers)
{
    const char* bad[] =
    {
        "{\"a\" 1}", "{\"a\":1 \"b\":2}", "{\"a\":1,}", "{\"a\":}", "{a:1}",
        "[1 2]", "[1,]", "[,1]", "[1,,2]", "[1}", "[{\"a\":2]",
    };
    for (uptr i = 0; i < ArrayCount(bad); i += 1)
    {
        JsonReader json = testJson(bad[i]);
        jsonSkipValue(&json);
        Expect(json.failed && json.at == json.end);
    }
}

Test(JsonJunk)
{
    // NOTE: The caller checks for leftover bytes after the reply.
    JsonReader json = testJson("{} \n junk");
    jsonSkipValue(&json);
    Expect(!json.failed);
    ExpectEq(jsonPeek(&json), 'j');
    jsonSkipValue(&json);
    Expect(json.failed && json.at == json.end);

    json = testJson("[1junk, false]");
    jsonSkipValue(&json);
    Expect(json.failed && json.at == json.end);
}

Test(JsonTruncatedReply)
{
    Str8 reply = Str8Lit("[ true, -5368709120, \"a\\\"\xF0\x9F\x98\x80\\ud83d\\ude00\", "
                         "{\"x\":[false, null, 2.5e-2]} ]");
    // NOTE: End every prefix at the first uncommitted page so even a one-byte lookahead past it faults.
    MemoryStack input = mmStackReserve(2 * MM_COMMIT_STEP);
    Require(mmStackPush(&input, MM_COMMIT_STEP));
    u8* end = input.memory + input.committed;
    for (uptr size = 0; size <= reply.size; size += 1)
    {
        u8* start = end - size;
        memcpy(start, reply.data, size);
        JsonReader json =
        {
            .at = start,
            .end = end,
        };
        JsonReader skipped = json;
        jsonSkipValue(&skipped);
        ExpectEq(skipped.failed != 0, size < reply.size);
        Expect(skipped.at == end);

        u32 memory[32];
        MemoryStack stack = mmStackCreate(memory, sizeof(memory));
        jsonExpect(&json, '[');
        jsonBool(&json);
        jsonExpect(&json, ',');
        jsonInteger(&json);
        jsonExpect(&json, ',');
        jsonString(&stack, &json);
        jsonExpect(&json, ',');
        jsonSkipValue(&json);
        jsonExpect(&json, ']');
        ExpectEq(json.failed != 0, size < reply.size);
        Expect(json.at == end);
    }
    sysFreePages(input.memory);
}

Test(JsonInvalidValues)
{
    const char* bad[] =
    {
        "-", "- 1", "01", "-01", "1.", "1.e2", "1e", "1E+", "1e-", "+1", ".1", "1-2",
        "[1[]]", "[{}{}]", "{\"a\":1{}}", "{\"\\q\":0}", "\"\\u123z\"", "\"\\v\"", "\"\t\"",
        "\"\x80\"", "\"\\ud800\"", "\"\\udc00\"", "truefalse", "nul", "NaN", "Infinity",
    };
    for (uptr i = 0; i < ArrayCount(bad); i += 1)
    {
        JsonReader json = testJson(bad[i]);
        jsonSkipValue(&json);
        Expect(json.failed && json.at == json.end);
    }

    JsonReader json = testJson("null");
    jsonBool(&json);
    Expect(json.failed);

    char nested[2048];
    memset(nested, '[', sizeof(nested) - 1);
    nested[sizeof(nested) - 1] = 0;
    json = testJson(nested);
    jsonSkipValue(&json);
    Expect(json.failed);
}
