#include "Rclone.h"
#include "Platform.h"

#include <string.h>

#include <stb/stb_sprintf.h>

// librclone.dll's exports (librclone/librclone.go), linked through librclone/librclone.lib.
typedef struct RcloneRPCResult
{
    char* output;
    int status;
} RcloneRPCResult;

__declspec(dllimport) void RcloneInitialize(void);
__declspec(dllimport) RcloneRPCResult RcloneRPC(char* method, char* input);
__declspec(dllimport) void RcloneFreeString(char* str);

// NOTE: Only '\' needs escaping: Windows paths can't hold '"' or control characters.
static char* rcJsonEscape(char* at, const u8* s, uptr size)
{
    for (uptr i = 0; i < size; i += 1)
    {
        if (s[i] == '\\')
        {
            *at = '\\';
            at += 1;
        }
        *at = (char)s[i];
        at += 1;
    }
    return at;
}

// Returns {"<key>": "<exeDirectory + file>"} as JSON, or 0 when the stack is full.
static char* rcJsonPath(MemoryStack* stack, const char* key, Str8 exeDirectory, const char* file)
{
    uptr keySize = strlen(key);
    uptr fileSize = strlen(file);
    char* result = mmStackPush(stack, keySize + 2 * (exeDirectory.size + fileSize) + 9);
    if (!result)
    {
        return 0;
    }
    char* at = result;
    memcpy(at, "{\"", 2);
    at += 2;
    memcpy(at, key, keySize);
    at += keySize;
    memcpy(at, "\": \"", 4);
    at += 4;
    at = rcJsonEscape(at, exeDirectory.data, exeDirectory.size);
    at = rcJsonEscape(at, (const u8*)file, fileSize);
    memcpy(at, "\"}", 3);
    return result;
}

// NOTE: Both calls run before RcloneInitialize, which loads the config and opens the log file.
static b32 rcSetPaths(MemoryStack* scratch, Str8 exeDirectory)
{
    char* config = rcJsonPath(scratch, "path", exeDirectory, "rclone.conf");
    char* log = rcJsonPath(scratch, "File", exeDirectory, "rclone.log");
    if (!config || !log)
    {
        LogError("rclone: out of memory");
        return 0;
    }
    Str8 output = {0};
    if (rcCall(scratch, "config/setpath", config, &output) != 200)
    {
        LogError("rclone: config/setpath failed: %.*s", (int)output.size, (char*)output.data);
        return 0;
    }
    // NOTE: options/set takes rclone's Go field names ("File", not "log_file") and ignores unknown ones.
    char input[] = "{\"log\": ";
    char* options = mmStackPush(scratch, sizeof(input) + strlen(log) + 1);
    if (!options)
    {
        LogError("rclone: out of memory");
        return 0;
    }
    stbsp_sprintf(options, "%s%s}", input, log);
    if (rcCall(scratch, "options/set", options, &output) != 200)
    {
        LogError("rclone: options/set failed: %.*s", (int)output.size, (char*)output.data);
        return 0;
    }
    return 1;
}

b32 rcInit(MemoryStack* scratch, Str8 exeDirectory)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    b32 ok = rcSetPaths(scratch, exeDirectory);
    if (ok)
    {
        RcloneInitialize();
    }
    mmStackRewind(scratch, mark);
    return ok;
}

i32 rcCall(MemoryStack* stack, const char* method, const char* input, Str8* output)
{
    RcloneRPCResult result = RcloneRPC((char*)method, (char*)input);
    uptr size = strlen(result.output);
    output->data = mmStackPush(stack, size);
    output->size = 0;
    if (output->data)
    {
        memcpy(output->data, result.output, size);
        output->size = size;
    }
    RcloneFreeString(result.output);
    return result.status;
}
