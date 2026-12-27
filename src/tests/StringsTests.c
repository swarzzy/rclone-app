// Str32 helpers (Strings.c).

Test(Str32Compare)
{
    Expect(str32Equals(Str32Lit("size"), Str32Lit("size")));
    Expect(!str32Equals(Str32Lit("size"), Str32Lit("siz")));
    Expect(str32Equals(Str32Lit(""), Str32Lit("")));
    Expect(str32StartsWith(Str32Lit("size=12"), Str32Lit("size=")));
    Expect(str32StartsWith(Str32Lit("été"), Str32Lit("é")));
    Expect(!str32StartsWith(Str32Lit("si"), Str32Lit("size")));
    ExpectEq(str32GetHexDigitValue('7'), 7);
    ExpectEq(str32GetHexDigitValue('b'), 11);
    ExpectEq(str32GetHexDigitValue('F'), 15);
    ExpectEq(str32GetHexDigitValue('g'), -1);
    ExpectEq(str32GetHexDigitValue(0x0661), -1); // NOTE: Arabic-Indic one is not a hex digit.
}

Test(Str32Concatenate)
{
    u32 buffer[4];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    Str32 text = str32Concat(&stack, Str32Lit("a\u0444"), Str32Lit("b"));
    Expect(str32Equals(text, Str32Lit("a\u0444b")));
    ExpectEq(str32Concat(&stack, Str32Lit(""), Str32Lit("")).size, 0);
    ExpectEq(str32Concat(&stack, Str32Lit("a"), Str32Lit("b")).size, 0); // NOTE: The stack is full.
}

Test(Str32ParentPath)
{
    Expect(str32Equals(str32GetParentPath(Str32Lit("a/b/c")), Str32Lit("a/b")));
    Expect(str32Equals(str32GetParentPath(Str32Lit("a")), Str32Lit("")));
    Expect(str32Equals(str32GetParentPath(Str32Lit("")), Str32Lit("")));
}
