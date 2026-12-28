Test(IniRoundTrip)
{
    u8 bytes[128] = {0};
    IniWriter writer =
    {
        .buffer = bytes,
        .capacity = sizeof(bytes),
    };
    Require(iniWriteSection(&writer, Str8Lit("first")));
    Require(iniWriteValue(&writer, Str8Lit("secret"), Str8Lit(" a=b;# ")));
    Require(iniWriteValue(&writer, Str8Lit("bucket"), Str8Lit("")));
    Require(iniWriteSection(&writer, Str8Lit("second")));
    IniReader reader =
    {
        .remaining =
        {
            .data = bytes,
            .size = writer.size,
        },
    };
    IniEntry entry = {0};
    Require(iniReadNext(&reader, &entry));
    Expect(entry.isSection && iniEquals(entry.value, "first"));
    Require(iniReadNext(&reader, &entry));
    Expect(!entry.isSection && iniEquals(entry.key, "secret") && iniEquals(entry.value, " a=b;# "));
    Require(iniReadNext(&reader, &entry));
    Expect(iniEquals(entry.key, "bucket") && !entry.value.size);
    Require(iniReadNext(&reader, &entry));
    Expect(entry.isSection && iniEquals(entry.value, "second"));
    Expect(!iniReadNext(&reader, &entry));
}

Test(IniReadAndRejectInvalidWrites)
{
    IniReader reader =
    {
        .remaining = Str8Lit("\xEF\xBB\xBF[remote]\r\n  ; comment\r\n \t\r\nbad line\r\nendpoint=https://example.test"),
    };
    IniEntry entry = {0};
    Require(iniReadNext(&reader, &entry));
    Expect(entry.isSection && iniEquals(entry.value, "remote"));
    Require(iniReadNext(&reader, &entry));
    Expect(iniEquals(entry.key, "endpoint") && iniEquals(entry.value, "https://example.test"));
    Expect(!iniReadNext(&reader, &entry));
    Expect(reader.hasInvalidLine);

    u8 bytes[8] = {0};
    IniWriter writer =
    {
        .buffer = bytes,
        .capacity = sizeof(bytes),
    };
    Expect(!iniWriteSection(&writer, Str8Lit("bad]name")));
    Expect(!iniWriteValue(&writer, Str8Lit("k"), Str8Lit("a\nb")));
    Expect(!iniWriteValue(&writer, Str8Lit("k"), Str8Lit("too long")));
    ExpectEq(writer.size, 0);
    Expect(iniWriteValue(&writer, Str8Lit("k"), Str8Lit("12345")));
    ExpectEq(writer.size, sizeof(bytes));
}
