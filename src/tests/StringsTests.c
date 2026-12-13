// Str32 helpers (Strings.c).

Test(Str32Compare)
{
    Expect(str32Equals(Str32Lit("size"), Str32Lit("size")));
    Expect(!str32Equals(Str32Lit("size"), Str32Lit("siz")));
    Expect(str32Equals(Str32Lit(""), Str32Lit("")));
    Expect(str32StartsWith(Str32Lit("size=12"), Str32Lit("size=")));
    Expect(str32StartsWith(Str32Lit("été"), Str32Lit("é")));
    Expect(!str32StartsWith(Str32Lit("si"), Str32Lit("size")));
    ExpectEq(str32HexDigit('7'), 7);
    ExpectEq(str32HexDigit('b'), 11);
    ExpectEq(str32HexDigit('F'), 15);
    ExpectEq(str32HexDigit('g'), -1);
    ExpectEq(str32HexDigit(0x0661), -1); // NOTE: Arabic-Indic one is not a hex digit.
}

Test(Str32ParentPath)
{
    Expect(str32Equals(str32GetParentPath(Str32Lit("a/b/c")), Str32Lit("a/b")));
    Expect(str32Equals(str32GetParentPath(Str32Lit("a")), Str32Lit("")));
    Expect(str32Equals(str32GetParentPath(Str32Lit("")), Str32Lit("")));
}

Test(Str32CopyText)
{
    _Alignas(16) u8 buffer[64];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    Str32 copy = str32Copy(&stack, Str32Lit("café"));
    Expect(str32Equals(copy, Str32Lit("café")));
    Expect(copy.data != Str32Lit("café").data);
    Expect(str32Copy(&stack, Str32Lit("")).size == 0);
    Str32 tooLong = str32Copy(&stack, Str32Lit("seventeen letters"));
    ExpectEq(tooLong.size, 0);
}
