// Str8 helpers (Strings.c).

Test(Str8Compare)
{
    Expect(str8Equals(Str8Lit("size"), Str8Lit("size")));
    Expect(!str8Equals(Str8Lit("size"), Str8Lit("siz")));
    Expect(str8Equals(Str8Lit(""), Str8Lit("")));
    Expect(str8StartsWith(Str8Lit("size=12"), Str8Lit("size=")));
    Expect(str8StartsWith(Str8Lit("été"), Str8Lit("é")));
    Expect(!str8StartsWith(Str8Lit("si"), Str8Lit("size")));
    ExpectEq(str8GetHexDigitValue('7'), 7);
    ExpectEq(str8GetHexDigitValue('b'), 11);
    ExpectEq(str8GetHexDigitValue('F'), 15);
    ExpectEq(str8GetHexDigitValue('g'), -1);
    ExpectEq(str8GetHexDigitValue(0x0661), -1); // NOTE: Arabic-Indic one is not a hex digit.
}

Test(Str8Concatenate)
{
    u8 buffer[4];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    Str8 text = str8Concat(&stack, Str8Lit("a\u0444"), Str8Lit("b"));
    Expect(str8Equals(text, Str8Lit("a\u0444b")));
    ExpectEq(str8Concat(&stack, Str8Lit(""), Str8Lit("")).size, 0);
    ExpectEq(str8Concat(&stack, Str8Lit("a"), Str8Lit("b")).size, 0); // NOTE: The stack is full.
}

Test(Str8Formatting)
{
    u8 buffer[8];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    Str8 name = Str8Lit("\u0444?");
    name.size = 2;
    Str8 text = str8Format(&stack, "%.*s=%d", (int)name.size, (const char*)name.data, 42);
    Expect(str8Equals(text, Str8Lit("\u0444=42")));
    ExpectEq(str8Format(&stack, "%d", 123456).size, 0); // NOTE: The stack is full.
}

Test(Str8ParentPath)
{
    Expect(str8Equals(str8GetParentPath(Str8Lit("a/b/c")), Str8Lit("a/b")));
    Expect(str8Equals(str8GetParentPath(Str8Lit("a")), Str8Lit("")));
    Expect(str8Equals(str8GetParentPath(Str8Lit("")), Str8Lit("")));
}
