// The JSON reader (Json.c).

static JsonReader testMakeJson(const char* text)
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
    JsonReader json = testMakeJson(" \t\r\n[ \t] \r\n");
    const u8* start = json.at;
    ExpectEq(jsonPeek(&json), '[');
    ExpectEq(json.at - start, 4);
    Expect(!jsonAccept(&json, '{'));
    Expect(!json.hasFailed);
    ExpectEq(jsonPeek(&json), '[');
    Expect(jsonAccept(&json, '['));
    jsonExpect(&json, ']');
    ExpectEq(jsonPeek(&json), 0);
    Expect(!jsonAccept(&json, ','));
    Expect(!json.hasFailed && json.at == json.end);
}

Test(JsonFailureStopsIteration)
{
    JsonReader json = testMakeJson(", \"more\": [1, 2]}");
    jsonExpect(&json, ':');
    Expect(json.hasFailed && json.at == json.end);
    Str8 key = {0};
    Expect(!jsonNextMember(&json, &key));
    Expect(!jsonNextItem(&json));
    ExpectEq(jsonPeek(&json), 0);
    Expect(json.hasFailed && json.at == json.end);
}

Test(JsonEmptyContainers)
{
    JsonReader json = testMakeJson("[ { \t}, [\n] ]");
    Str8 key = {0};
    Require(jsonNextItem(&json));
    Expect(!jsonNextMember(&json, &key));
    Require(jsonNextItem(&json));
    Expect(!jsonNextItem(&json));
    Expect(!jsonNextItem(&json));
    Expect(!json.hasFailed && json.at == json.end);
}

Test(JsonMemberOrder)
{
    JsonReader json = testMakeJson("[{\"a\":1, \"ab\":2}, { \"ab\" : 2, \"a\" : 1 }]");
    for (u32 i = 0; i < 2; i += 1)
    {
        Require(jsonNextItem(&json));
        Str8 key = {0};
        i64 valueOfA = 0;
        i64 valueOfAb = 0;
        while (jsonNextMember(&json, &key))
        {
            if (jsonKeyIs(key, "a"))
            {
                valueOfA = jsonReadInteger(&json);
            }
            else
            {
                Expect(jsonKeyIs(key, "ab"));
                valueOfAb = jsonReadInteger(&json);
            }
        }
        ExpectEq(valueOfA, 1);
        ExpectEq(valueOfAb, 2);
    }
    Expect(!jsonNextItem(&json));
    Expect(!json.hasFailed && json.at == json.end);
}

Test(JsonRawKeys)
{
    // NOTE: Field names are compared in place, with escapes still in the reply.
    JsonReader json = testMakeJson("{\"A\\\"\\u0062\":0, \"\":1}");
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
    Expect(!json.hasFailed && json.at == json.end);
}

Test(JsonSkipValues)
{
    // NOTE: The comma belongs to the caller.
    const char* values[] =
    {
        "-0,", "-0.0E+0,", "1e0,", "9e999999,", "18446744073709551616,",
        " 0,", "-23,", "0.125,", "-1.2e-3,", "5E+12,", "true,", "false,", "null,",
        "\"a\\\"],}[\\\\\",", "{},", "[],",
    };
    for (uptr i = 0; i < ArrayCount(values); i += 1)
    {
        JsonReader json = testMakeJson(values[i]);
        jsonSkipValue(&json);
        Expect(!json.hasFailed);
        ExpectEq(jsonPeek(&json), ',');
    }
}

Test(JsonSkipNested)
{
    // NOTE: The unmatched brackets inside the string must not end any of the arrays.
    JsonReader json = testMakeJson("{\"skip\":[[[[[[[[{\"more\":[[[[[[[["
                               "\"a\\\" ]]}\", null"
                               "]]]]]]]]}]]]]]]]], \"keep\":7}");
    Str8 key = {0};
    Require(jsonNextMember(&json, &key));
    jsonSkipValue(&json);
    Require(jsonNextMember(&json, &key));
    Expect(jsonKeyIs(key, "keep"));
    ExpectEq(jsonReadInteger(&json), 7);
    Expect(!jsonNextMember(&json, &key));
    Expect(!json.hasFailed && json.at == json.end);
}

Test(JsonBool)
{
    JsonReader json = testMakeJson("[ \ntrue, false ]");
    Require(jsonNextItem(&json));
    Expect(jsonReadBool(&json));
    Require(jsonNextItem(&json));
    Expect(!jsonReadBool(&json));
    Expect(!jsonNextItem(&json));
    Expect(!json.hasFailed && json.at == json.end);
}

Test(JsonBadBool)
{
    JsonReader json = testMakeJson("trueish, false");
    Expect(!jsonReadBool(&json));
    Expect(json.hasFailed && json.at == json.end);

    json = testMakeJson("fals");
    Expect(!jsonReadBool(&json));
    Expect(json.hasFailed && json.at == json.end);
}

Test(JsonInteger)
{
    JsonReader json = testMakeJson(" 0, -17, 5368709120, 9223372036854775807, -9223372036854775808");
    ExpectEq(jsonReadInteger(&json), 0);
    jsonExpect(&json, ',');
    ExpectEq(jsonReadInteger(&json), -17);
    jsonExpect(&json, ',');
    ExpectEq(jsonReadInteger(&json), 5368709120ll);
    jsonExpect(&json, ',');
    ExpectEq(jsonReadInteger(&json), INT64_MAX);
    jsonExpect(&json, ',');
    ExpectEq(jsonReadInteger(&json), INT64_MIN);
    Expect(!json.hasFailed && json.at == json.end);
}

Test(JsonNumber)
{
    JsonReader json = testMakeJson(" 0, -2.5, 1048576.25, 1.5e3");
    Expect(jsonReadNumber(&json) == 0.0);
    jsonExpect(&json, ',');
    Expect(jsonReadNumber(&json) == -2.5);
    jsonExpect(&json, ',');
    Expect(jsonReadNumber(&json) == 1048576.25);
    jsonExpect(&json, ',');
    Expect(jsonReadNumber(&json) == 1500.0);
    Expect(!json.hasFailed && json.at == json.end);

    static const char* const invalidTexts[] = {"", "x", "1.", "null", "1111111111111111111111111111111111111111111111111111111111111111"};
    for (u32 i = 0; i < ArrayCount(invalidTexts); i += 1)
    {
        json = testMakeJson(invalidTexts[i]);
        jsonReadNumber(&json);
        Expect(json.hasFailed);
    }
}

Test(JsonBadInteger)
{
    const char* invalidTexts[] =
    {
        "01", "-01", "1.5", "1e2", "-, 1", "- 1", "+1", "null",
        "9223372036854775808, 1", "-9223372036854775809", "18446744073709551616",
    };
    for (uptr i = 0; i < ArrayCount(invalidTexts); i += 1)
    {
        JsonReader json = testMakeJson(invalidTexts[i]);
        jsonReadInteger(&json);
        Expect(json.hasFailed && json.at == json.end);
    }
}

static b32 testDoesJsonStringMatch(const char* text, Str32 expected)
{
    u32 memory[64];
    MemoryStack stack = mmStackCreate(memory, sizeof(memory));
    JsonReader json = testMakeJson(text);
    Str32 value = jsonReadString(&stack, &json);
    return !json.hasFailed && json.at == json.end && str32Equals(value, expected);
}

Test(JsonStringUtf8)
{
    Expect(testDoesJsonStringMatch(" \"plain text\"", Str32Lit("plain text")));
    Expect(testDoesJsonStringMatch("\"a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z\"", Str32Lit("a\u00e9\u20ac\U0001f600z")));
}

Test(JsonStringEscapes)
{
    Expect(testDoesJsonStringMatch("\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"", Str32Lit("\"\\/\b\f\n\r\t")));
    // NOTE: A decoded NUL must not cut the string short.
    Expect(testDoesJsonStringMatch("\"\\u0026\\u0000\\u00Fc\\u20ac\"", Str32Lit("&\0\u00fc\u20ac")));
}

Test(JsonStringSurrogates)
{
    Expect(testDoesJsonStringMatch("\"\\uD800\\uDC00\\ud83d\\ude00\\uDBFF\\uDFFF\"", Str32Lit("\U00010000\U0001f600\U0010ffff")));
    Expect(testDoesJsonStringMatch("\"\xef\xbf\xbd\"", Str32Lit("\ufffd")));
}

Test(JsonEscape)
{
    Str8 input = Str8Lit("\0\n\t\x1f\\\"/\xc3\xa9");
    char buffer[128];
    buffer[0] = '"';
    char* end = jsonEscape(buffer + 1, input.data, input.size);
    *end = '"';
    end[1] = 0;
    Expect(testDoesJsonStringMatch(buffer, Str32Lit("\0\n\t\x1f\\\"/\u00e9")));
}

Test(JsonStringStackFull)
{
    // NOTE: An empty string needs no space. The next one must fail even though it also returns size 0.
    MemoryStack stack = {0};
    JsonReader json = testMakeJson("[\"\", \"x\", 1]");
    Require(jsonNextItem(&json));
    ExpectEq(jsonReadString(&stack, &json).size, 0);
    Expect(!json.hasFailed);
    Require(jsonNextItem(&json));
    ExpectEq(jsonReadString(&stack, &json).size, 0);
    Expect(json.hasFailed && json.hasAllocationError && json.at == json.end);
    Expect(!jsonNextItem(&json));
}

Test(JsonBadEscapes)
{
    const char* invalidTexts[] =
    {
        "\"a\\x\", 1", "\"\\u00g0\"", "\"\\u123\"", "\"\\ud800\\uZZZZ\"",
        // NOTE: Valid low-surrogate digits with each byte of the required \u prefix wrong in turn.
        "\"\\ud800xudc00\"", "\"\\ud800\\ndc00\"",
        "\"\\ud800abcdef\"", "\"\\ud800\\n1234\"", "\"\\ud800\\u0000\"",
        "\"\\udbff\\udbff\"", "\"\\ud800\\ue000\"", "\"\\ud800\\uffff\"",
        "\"\\udc00\\ud800\"", "\"\\udfff\"", "\"\\U00000041\"",
    };
    for (uptr i = 0; i < ArrayCount(invalidTexts); i += 1)
    {
        u32 memory[32];
        MemoryStack stack = mmStackCreate(memory, sizeof(memory));
        JsonReader json = testMakeJson(invalidTexts[i]);
        JsonReader skipped = json;
        jsonSkipValue(&skipped);
        Expect(skipped.hasFailed && skipped.at == skipped.end);

        ExpectEq(jsonReadString(&stack, &json).size, 0);
        Expect(json.hasFailed && json.at == json.end);
    }
}

Test(JsonBadContainers)
{
    const char* invalidTexts[] =
    {
        "{\"a\" 1}", "{\"a\":1 \"b\":2}", "{\"a\":1,}", "{\"a\":}", "{a:1}",
        "[1 2]", "[1,]", "[,1]", "[1,,2]", "[1}", "[{\"a\":2]",
    };
    for (uptr i = 0; i < ArrayCount(invalidTexts); i += 1)
    {
        JsonReader json = testMakeJson(invalidTexts[i]);
        jsonSkipValue(&json);
        Expect(json.hasFailed && json.at == json.end);
    }
}

Test(JsonJunk)
{
    // NOTE: The caller checks for leftover bytes after the reply.
    JsonReader json = testMakeJson("{} \n junk");
    jsonSkipValue(&json);
    Expect(!json.hasFailed);
    ExpectEq(jsonPeek(&json), 'j');
    jsonSkipValue(&json);
    Expect(json.hasFailed && json.at == json.end);

    json = testMakeJson("[1junk, false]");
    jsonSkipValue(&json);
    Expect(json.hasFailed && json.at == json.end);
}

Test(JsonTruncatedReply)
{
    Str8 reply = Str8Lit("[ true, -5368709120, \"a\\\"\xF0\x9F\x98\x80\\ud83d\\ude00\", "
                         "{\"\\u0061\":[false, null, 2.5e-2, -0.02E+10, 1e3, {}, [], "
                         "\"\\\"\\\\\\/\\b\\f\\n\\r\\t\\u0000\xc2\x80\xe0\xa0\x80\xef\xbf\xbd\"]} ]");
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
        ExpectEq(skipped.hasFailed != 0, size < reply.size);
        Expect(skipped.at == end);

        u32 memory[32];
        MemoryStack stack = mmStackCreate(memory, sizeof(memory));
        jsonExpect(&json, '[');
        jsonReadBool(&json);
        jsonExpect(&json, ',');
        jsonReadInteger(&json);
        jsonExpect(&json, ',');
        jsonReadString(&stack, &json);
        jsonExpect(&json, ',');
        jsonSkipValue(&json);
        jsonExpect(&json, ']');
        ExpectEq(json.hasFailed != 0, size < reply.size);
        Expect(json.at == end);
    }
    sysFreePages(input.memory);
}

Test(JsonInvalidValues)
{
    const char* invalidTexts[] =
    {
        "", " \r\n\t", "\v0", "\f1", "TRUE", "truE", "falsE", "nulL", "nullx", "false0",
        "--1", "0x1", "0.e0", "1.2.3", "1e++2", "1e+-1", "1e 2", "1e2e3", "1e2.0",
        "-", "- 1", "01", "-01", "1.", "1.e2", "1e", "1E+", "1e-", "+1", ".1", "1-2",
        "[1[]]", "[{}{}]", "{\"a\":1{}}", "{\"\\q\":0}", "\"\\u123z\"", "\"\\v\"", "\"\t\"",
        "\"\xc0\x80\"", "\"\xc1\xbf\"", "\"\xf5\x80\x80\x80\"", "\"\xff\xbf\xbf\xbf\"",
        "{\"\xed\xa0\x80\":1}", "\"\xe2\x82\\n\"", "\"\xf0\x90\x80\"",
        "\"\x80\"", "\"\\ud800\"", "\"\\udc00\"", "truefalse", "nul", "NaN", "Infinity",
    };
    for (uptr i = 0; i < ArrayCount(invalidTexts); i += 1)
    {
        JsonReader json = testMakeJson(invalidTexts[i]);
        jsonSkipValue(&json);
        Expect(json.hasFailed && json.at == json.end);
    }

    JsonReader json = testMakeJson("null");
    jsonReadBool(&json);
    Expect(json.hasFailed);
}

Test(JsonDepthLimit)
{
    // NOTE: Complete documents, so only the depth limit can reject them.
    for (u32 depth = JSON_MAX_DEPTH - 1; depth <= JSON_MAX_DEPTH + 1; depth += 1)
    {
        char nested[6 * (JSON_MAX_DEPTH + 1) + 2];
        char* at = nested;
        for (u32 i = 0; i < depth; i += 1)
        {
            if (i % 2)
            {
                memcpy(at, "{\"a\":", 5);
                at += 5;
            }
            else
            {
                *at++ = '[';
            }
        }
        *at++ = '0';
        for (u32 i = depth; i; i -= 1)
        {
            *at++ = i % 2 ? ']' : '}';
        }
        *at = 0;

        JsonReader json = testMakeJson(nested);
        jsonSkipValue(&json);
        ExpectEq(json.hasFailed != 0, depth > JSON_MAX_DEPTH);
        Expect(json.at == json.end);
        if (!json.hasFailed)
        {
            ExpectEq(json.depth, 0);
        }
    }
}

Test(JsonEmbeddedNul)
{
    // NOTE: strlen would silently cut these inputs before the offending byte.
    Str8 invalidTexts[] =
    {
        Str8Lit("0\0"), Str8Lit("true\0,"), Str8Lit("nu\0l"), Str8Lit("\"\0\""),
        Str8Lit("\"\\\0\""), Str8Lit("\"\\u00\0a\""), Str8Lit("{\"a\0b\":1}"),
        Str8Lit("[1,\0]"), Str8Lit("{\"x\":null\0}"),
    };
    for (uptr i = 0; i < ArrayCount(invalidTexts); i += 1)
    {
        JsonReader json =
        {
            .at = invalidTexts[i].data,
            .end = invalidTexts[i].data + invalidTexts[i].size,
        };
        jsonSkipValue(&json);
        Expect(json.hasFailed && json.at == json.end);
    }
}

Test(JsonControlBytes)
{
    u8 controls[32];
    for (u32 i = 0; i < ArrayCount(controls); i += 1)
    {
        controls[i] = (u8)i;
        u8 raw[] = {'"', (u8)i, '"'};
        JsonReader json =
        {
            .at = raw,
            .end = raw + sizeof(raw),
        };
        jsonSkipValue(&json);
        Expect(json.hasFailed && json.at == json.end);
    }

    char buffer[sizeof(controls) * JSON_ESCAPED_MAX + 2];
    buffer[0] = '"';
    char* end = jsonEscape(buffer + 1, controls, sizeof(controls));
    Require(end == buffer + sizeof(buffer) - 1);
    *end = '"';
    JsonReader json =
    {
        .at = (u8*)buffer,
        .end = (u8*)end + 1,
    };
    u32 memory[sizeof(buffer)];
    MemoryStack stack = mmStackCreate(memory, sizeof(memory));
    Str32 value = jsonReadString(&stack, &json);
    Require(!json.hasFailed && json.at == json.end && value.size == ArrayCount(controls));
    for (u32 i = 0; i < value.size; i += 1)
    {
        ExpectEq(value.data[i], i);
    }
}

Test(JsonUtf8Boundaries)
{
    u32 codepoints[] = {0x80, 0x7FF, 0x800, 0xD7FF};
    Str32 expected =
    {
        .data = codepoints,
        .size = ArrayCount(codepoints),
    };
    Expect(testDoesJsonStringMatch("\"\xc2\x80\xdf\xbf\xe0\xa0\x80\xed\x9f\xbf\"", expected));
    Expect(testDoesJsonStringMatch("\"\xee\x80\x80\xef\xbf\xbf\"", Str32Lit("\ue000\uffff")));
    Expect(testDoesJsonStringMatch("\"\xf0\x90\x80\x80\xf4\x8f\xbf\xbf\"", Str32Lit("\U00010000\U0010ffff")));
    Expect(testDoesJsonStringMatch("\"\\ud7ff\\ue000\\uffff\"", Str32Lit("\ud7ff\ue000\uffff")));

    // NOTE: A non-ASCII byte on its own is either illegal or a truncated sequence.
    for (u32 byte = 0x80; byte <= 0xFF; byte += 1)
    {
        char text[] = {'"', (char)byte, '"', 0};
        JsonReader json = testMakeJson(text);
        jsonSkipValue(&json);
        Expect(json.hasFailed && json.at == json.end);
    }

    // NOTE: Unicode table 3-7. Vary every continuation byte, including the restricted second bytes
    // that exclude overlong forms, surrogate encodings and values above U+10FFFF.
    const u8 sequences[][UTF8_MAX_BYTES] =
    {
        {0xC2, 0x80},
        {0xE0, 0xA0, 0x80},
        {0xE1, 0x80, 0x80},
        {0xED, 0x80, 0x80},
        {0xF0, 0x90, 0x80, 0x80},
        {0xF1, 0x80, 0x80, 0x80},
        {0xF4, 0x80, 0x80, 0x80},
    };
    for (uptr i = 0; i < ArrayCount(sequences); i += 1)
    {
        u8 lead = sequences[i][0];
        uptr size = lead < 0xE0 ? 2 : (lead < 0xF0 ? 3 : 4);
        for (uptr position = 1; position < size; position += 1)
        {
            u32 lowestByte = sequences[i][position];
            u32 highestByte = 0xBF;
            if (position == 1 && (lead == 0xED || lead == 0xF4))
            {
                highestByte = lead == 0xED ? 0x9F : 0x8F;
            }

            u8 text[UTF8_MAX_BYTES + 2];
            text[0] = '"';
            memcpy(text + 1, sequences[i], size);
            text[size + 1] = '"';
            for (u32 byte = 0; byte <= 0xFF; byte += 1)
            {
                text[position + 1] = (u8)byte;
                JsonReader json =
                {
                    .at = text,
                    .end = text + size + 2,
                };
                JsonReader skipped = json;
                jsonSkipValue(&skipped);
                b32 isInvalid = byte < lowestByte || byte > highestByte;
                ExpectEq(skipped.hasFailed != 0, isInvalid);
                Expect(skipped.at == skipped.end);

                u32 memory[UTF8_MAX_BYTES];
                MemoryStack stack = mmStackCreate(memory, sizeof(memory));
                Str32 value = jsonReadString(&stack, &json);
                ExpectEq(json.hasFailed != 0, isInvalid);
                ExpectEq(value.size, !isInvalid);
                Expect(json.at == json.end);
            }
        }
    }
}

Test(JsonWriteObjectLine)
{
    JsonField fields[] =
    {
        jsonMakeTextField("key\"", Str32Lit("\"\\\n\0\U0001f600")),
        jsonMakeNumberField("size", UINT64_MAX),
        jsonMakeTextField("empty", Str32Lit("")),
        jsonMakeNumberField("zero", 0),
    };
    Str8 expected = Str8Lit("{\"key\\\"\":\"\\\"\\\\\\u000a\\u0000\xf0\x9f\x98\x80\","
                            "\"size\":18446744073709551615,\"empty\":\"\",\"zero\":0}\n");
    u8 memory[512];
    MemoryStack stack = mmStackCreate(memory, sizeof(memory));
    Str8 line = jsonWriteObjectLine(&stack, fields, ArrayCount(fields));
    Require(line.size == expected.size);
    Expect(!memcmp(line.data, expected.data, line.size));

    line = jsonWriteObjectLine(&stack, 0, 0);
    Expect(line.size == 3 && !memcmp(line.data, "{}\n", 3));

    MemoryStack full = {0};
    line = jsonWriteObjectLine(&full, fields, ArrayCount(fields));
    Expect(!line.data && !line.size);
}

static b32 testReadObjectLine(MemoryStack* stack, Str8 line, JsonField* fields)
{
    Str32 noText = {0};
    fields[0] = jsonMakeTextField("name", noText);
    fields[1] = jsonMakeNumberField("size", 0);
    MemoryStackMark empty = {0};
    mmStackRewind(stack, empty);
    return jsonReadObjectLine(stack, line, fields, 2);
}

Test(JsonReadObjectLine)
{
    u8 memory[256];
    MemoryStack stack = mmStackCreate(memory, sizeof(memory));
    JsonField fields[2];
    // NOTE: Any order, other members skipped, the last of a repeated member counts.
    Expect(testReadObjectLine(&stack, Str8Lit("{\"other\":[{\"size\":1}],\"size\":7,\"name\":\"a\\n\\u0444\",\"size\":8}"), fields));
    Expect(str32Equals(fields[0].text, Str32Lit("a\n\u0444")));
    ExpectEq(fields[1].number, 8);
    Expect(testReadObjectLine(&stack, Str8Lit(" { \"name\" : \"\" , \"size\" : 0 } "), fields));
    ExpectEq(fields[0].text.size, 0);

    const Str8 invalidLines[] =
    {
        Str8Lit(""),
        Str8Lit("{}"),
        Str8Lit("[]"),
        Str8Lit("{\"name\":\"a\"}"),
        Str8Lit("{\"name\":\"a\",\"name\":\"b\"}"),
        Str8Lit("{\"name\":\"a\",\"size\":\"1\"}"),
        Str8Lit("{\"name\":1,\"size\":1}"),
        Str8Lit("{\"name\":\"a\",\"size\":-1}"),
        Str8Lit("{\"name\":\"a\",\"size\":1.5}"),
        Str8Lit("{\"name\":\"a\",\"size\":1"),
        Str8Lit("{\"name\":\"a\",\"size\":1} x"),
    };
    for (u32 i = 0; i < ArrayCount(invalidLines); i += 1)
    {
        Expect(!testReadObjectLine(&stack, invalidLines[i], fields));
    }

    MemoryStack full = {0};
    Expect(!testReadObjectLine(&full, Str8Lit("{\"name\":\"a\",\"size\":1}"), fields));
}
