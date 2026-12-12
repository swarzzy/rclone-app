// librclone.dll from librclone/, copied next to the tests exe by the build. testContains is in UiTests.c.

static Str8 testExeDirectory(MemoryStack* stack)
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

// NOTE: How the path shows up in rclone's JSON: backslashes doubled, in quotes.
static const char* testJsonPath(MemoryStack* stack, Str8 directory, const char* file)
{
    char* result = mmStackPush(stack, 2 * directory.size + strlen(file) + 3);
    char* at = result;
    *at++ = '"';
    for (uptr i = 0; i < directory.size; i += 1)
    {
        if (directory.data[i] == '\\')
        {
            *at++ = '\\';
        }
        *at++ = (char)directory.data[i];
    }
    strcpy(at, file);
    strcat(at, "\"");
    return result;
}

// NOTE: rclone starts once per process and can't stop, so all librclone checks are one test.
Test(RcloneInit)
{
    MemoryStack stack = mmStackReserve(Megabytes(16));
    Str8 exeDirectory = testExeDirectory(&stack);
    HMODULE dll = LoadLibraryA("librclone.dll");
    Require(dll);
    RcloneLibrary library =
    {
        .initialize = (RcloneInitializeProc*)GetProcAddress(dll, "RcloneInitialize"),
        .rpc = (RcloneRpcProc*)GetProcAddress(dll, "RcloneRPC"),
        .freeString = (RcloneFreeStringProc*)GetProcAddress(dll, "RcloneFreeString"),
    };
    Require(library.initialize && library.rpc && library.freeString);
    Require(rcInit(&stack, &library, exeDirectory));

    Str8 output = {0};
    ExpectEq(rcCall(&stack, "core/version", "", &output), 200);
    // NOTE: The version go.mod pins, with no "-DEV": BuildRclone.cs sets it.
    Expect(testContains(output, "\"version\": \"v1.76.1\""));

    // NOTE: Our own config next to the exe, never the user's rclone.conf. JSON escapes the backslashes.
    ExpectEq(rcCall(&stack, "config/paths", "", &output), 200);
    Expect(testContains(output, testJsonPath(&stack, exeDirectory, "rclone.conf")));

    ExpectEq(rcCall(&stack, "options/get", "{\"blocks\": \"log\"}", &output), 200);
    Expect(testContains(output, testJsonPath(&stack, exeDirectory, "rclone.log")));

    ExpectEq(rcCall(&stack, "no/such/call", "", &output), 404);
}
