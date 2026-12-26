#define MM_SCOPE_NAME "Win32FileTests"

// NOTE: Saved keys decrypt only with this ID. If this fails, undo the change to the generator; never update the bytes.
Test(ProtectTextAppIdNeverChanges)
{
    static const u8 expected[WIN32_APP_ID_SIZE] =
    {
        0x90, 0xed, 0xd1, 0x6c, 0x3d, 0xf3, 0x2b, 0x75, 0xa1, 0xff, 0xf6, 0xe2, 0xb2, 0x84, 0x43, 0x06,
        0x7a, 0x7d, 0x70, 0x54, 0xda, 0x7c, 0x65, 0xb3, 0xe3, 0x5c, 0xb6, 0x3a, 0x84, 0xcd, 0x50, 0x37,
    };
    u8 appId[WIN32_APP_ID_SIZE];
    win32GenerateAppId(appId);
    Expect(memcmp(appId, expected, sizeof(expected)) == 0);
}

Test(ProtectTextRoundTrip)
{
    static _Alignas(16) u8 buffer[Kilobytes(8)];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    // NOTE: Non-ASCII, and as long as a remote field gets.
    u8 longBytes[1024];
    memset(longBytes, 'x', sizeof(longBytes));
    Str8 longText =
    {
        .data = longBytes,
        .size = sizeof(longBytes),
    };
    Str8 texts[] = {Str8Lit("s"), Str8Lit("a=b;\xD0\xBA\xD0\xBB\xD1\x8E\xD1\x87"), longText};
    for (u32 index = 0; index < ArrayCount(texts); index += 1)
    {
        MemoryStackMark mark = mmStackGetMark(&stack);
        Str8 text = texts[index];
        Str8 protectedText = {0};
        Str8 back = {0};
        Require(sysProtectText(&stack, text, &protectedText));
        // NOTE: App.c allows for this much (APP_PROTECTION_OVERHEAD, base64).
        Expect(protectedText.size <= (text.size + 512) * 4 / 3);
        Expect(!memchr(protectedText.data, '\n', protectedText.size) && !memchr(protectedText.data, 0, protectedText.size));
        Require(sysUnprotectText(&stack, protectedText, &back));
        ExpectEq(back.size, text.size);
        Expect(back.size == text.size && memcmp(back.data, text.data, text.size) == 0);
        mmStackRewind(&stack, mark);
    }
}

Test(ProtectTextRejectsBadInput)
{
    static _Alignas(16) u8 buffer[Kilobytes(8)];
    MemoryStack stack = mmStackCreate(buffer, sizeof(buffer));
    Str8 empty = {0};
    Str8 result = {0};
    Expect(!sysProtectText(&stack, empty, &result));
    Expect(!sysUnprotectText(&stack, empty, &result));
    Expect(!sysUnprotectText(&stack, Str8Lit("not base64!"), &result));
    Expect(!sysUnprotectText(&stack, Str8Lit("AAAA"), &result));

    Str8 protectedText = {0};
    Require(sysProtectText(&stack, Str8Lit("secret"), &protectedText));
    Str8 cut =
    {
        .data = protectedText.data,
        .size = protectedText.size / 2,
    };
    Expect(!sysUnprotectText(&stack, cut, &result));

    // NOTE: Another app ID doesn't decrypt it.
    g_Win32AppIdSeed ^= 1;
    Expect(!sysUnprotectText(&stack, protectedText, &result));
    g_Win32AppIdSeed ^= 1;
    Expect(sysUnprotectText(&stack, protectedText, &result));

    MemoryStack none = {0};
    Expect(!sysProtectText(&none, Str8Lit("secret"), &result));
    Expect(!sysUnprotectText(&none, protectedText, &result));
}

#undef MM_SCOPE_NAME
