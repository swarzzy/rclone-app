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
        Str8 unprotectedText = {0};
        Require(sysProtectText(&stack, text, &protectedText));
        // NOTE: App.c allows for this much (APP_PROTECTION_OVERHEAD, base64).
        Expect(protectedText.size <= (text.size + 512) * 4 / 3);
        Expect(!memchr(protectedText.data, '\n', protectedText.size));
        Expect(!memchr(protectedText.data, 0, protectedText.size));
        Require(sysUnprotectText(&stack, protectedText, &unprotectedText));
        ExpectEq(unprotectedText.size, text.size);
        Expect(unprotectedText.size == text.size && memcmp(unprotectedText.data, text.data, text.size) == 0);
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
    Str8 cutText =
    {
        .data = protectedText.data,
        .size = protectedText.size / 2,
    };
    Expect(!sysUnprotectText(&stack, cutText, &result));

    // NOTE: Another app ID doesn't decrypt it.
    g_Win32AppIdSeed ^= 1;
    Expect(!sysUnprotectText(&stack, protectedText, &result));
    g_Win32AppIdSeed ^= 1;
    Expect(sysUnprotectText(&stack, protectedText, &result));

    MemoryStack none = {0};
    Expect(!sysProtectText(&none, Str8Lit("secret"), &result));
    Expect(!sysUnprotectText(&none, protectedText, &result));
}

static Str8 testGetExeDirectory(MemoryStack* stack)
{
    char path[MAX_PATH];
    DWORD length = GetModuleFileNameA(NULL, path, ArrayCount(path));
    while (length > 0 && path[length - 1] != '\\')
    {
        length -= 1;
    }
    Str8 result =
    {
        .data = mmStackPush(stack, length),
        .size = length,
    };
    memcpy(result.data, path, length);
    return result;
}

// NOTE: Writes size bytes to path, last modified at modifiedTime100ns, Unix time in 100 ns.
static void testWriteLocalFile(MemoryStack* scratch, Str8 path, u32 size, i64 modifiedTime100ns)
{
    static const u8 BYTES[8] = {0};
    static const u64 UNIX_EPOCH_FILETIME_100NS = 116444736000000000; // NOTE: 1970 in 100 ns since 1601.
    MemoryStackMark mark = mmStackGetMark(scratch);
    wchar_t* widePath = win32ToWide(scratch, path, 0);
    HANDLE file = CreateFileW(widePath, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    DWORD writtenSize = 0;
    Assert(size <= sizeof(BYTES));
    Expect(WriteFile(file, BYTES, size, &writtenSize, 0));
    ULARGE_INTEGER ticks =
    {
        .QuadPart = UNIX_EPOCH_FILETIME_100NS + (u64)modifiedTime100ns,
    };
    FILETIME fileTime =
    {
        .dwLowDateTime = ticks.LowPart,
        .dwHighDateTime = ticks.HighPart,
    };
    Expect(SetFileTime(file, 0, 0, &fileTime));
    CloseHandle(file);
    mmStackRewind(scratch, mark);
}

Test(FileInfo)
{
    static const i64 MODIFIED_TIMES_100NS[] = {17000000001234567, -1234567}; // NOTE: One before 1970.
    MemoryStack stack = mmStackReserve(Megabytes(1));
    Str8 exeDirectory = testGetExeDirectory(&stack);
    Str8 folder = str8Concat(&stack, exeDirectory, Str8Lit("test-info"));
    // NOTE: A name can have up to 255 characters: with the folder's, the path is over Windows' usual 260.
    u8 name[250];
    memset(name, 'x', sizeof(name));
    name[0] = '\\';
    Str8 longName =
    {
        .data = name,
        .size = sizeof(name),
    };
    Str8 longFolder = str8Concat(&stack, folder, longName);
    Str8 paths[] =
    {
        str8Concat(&stack, folder, Str8Lit("\\a.txt")),
        str8Concat(&stack, longFolder, Str8Lit("\\a.txt")),
    };
    Str8 longPrefix = Str8Lit("\\\\?\\");
    Str8 prefixedFolder = str8Concat(&stack, longPrefix, folder);
    Str8 prefixedLongFolder = str8Concat(&stack, longPrefix, longFolder);
    wchar_t* wideFolder = win32ToWide(&stack, prefixedFolder, 0);
    wchar_t* wideLongFolder = win32ToWide(&stack, prefixedLongFolder, 0);
    CreateDirectoryW(wideFolder, 0);
    CreateDirectoryW(wideLongFolder, 0);
    Expect(paths[1].size > MAX_PATH);

    for (u32 i = 0; i < ArrayCount(paths); i += 1)
    {
        Str8 prefixedPath = str8Concat(&stack, longPrefix, paths[i]);
        testWriteLocalFile(&stack, prefixedPath, 4, MODIFIED_TIMES_100NS[i]);
        SysFileInfo file = sysGetFileInfo(&stack, paths[i]);
        Expect(file.doesExist && !file.isFolder);
        ExpectEq(file.size, 4);
        ExpectEq(file.modifiedTime100ns, MODIFIED_TIMES_100NS[i]);

        // NOTE: UI scripts give paths with a "/".
        paths[i].data[paths[i].size - sizeof("a.txt")] = '/';
        SysFileInfo sameFile = sysGetFileInfo(&stack, paths[i]);
        Expect(sameFile.doesExist);

        wchar_t* widePath = win32ToWide(&stack, prefixedPath, 0);
        DeleteFileW(widePath);
        SysFileInfo missing = sysGetFileInfo(&stack, paths[i]);
        Expect(!missing.doesExist && !missing.isFolder && !missing.size && !missing.modifiedTime100ns);
    }

    SysFileInfo folderInfo = sysGetFileInfo(&stack, folder);
    SysFileInfo longFolderInfo = sysGetFileInfo(&stack, longFolder);
    Expect(folderInfo.isFolder && !folderInfo.doesExist && !folderInfo.size);
    Expect(longFolderInfo.isFolder && !longFolderInfo.doesExist && !longFolderInfo.size);
    RemoveDirectoryW(wideLongFolder);
    RemoveDirectoryW(wideFolder);
    sysFreePages(stack.memory);
}

#undef MM_SCOPE_NAME
