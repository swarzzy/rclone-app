#include "Rclone.h"
#include "Platform.h"

#include <string.h>

#include <stb/stb_sprintf.h>

// NOTE: Mirrors librclone.go.
typedef struct RcloneRpcResult
{
    char* output;
    int status;
} RcloneRpcResult;

typedef void RcloneInitializeProc(void);
typedef RcloneRpcResult RcloneRpcProc(char* method, char* input);
typedef void RcloneFreeStringProc(char* str);

static struct
{
    RcloneRpcProc* rpc;
    RcloneFreeStringProc* freeString;
} g_Rclone;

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
    Str8 name = Str8Lit("librclone.dll");
    Str8 dll =
    {
        .data = mmStackPush(scratch, exeDirectory.size + name.size),
        .size = exeDirectory.size + name.size,
    };
    if (!dll.data)
    {
        LogError("rclone: out of memory");
        return 0;
    }
    memcpy(dll.data, exeDirectory.data, exeDirectory.size);
    memcpy(dll.data + exeDirectory.size, name.data, name.size);

    b32 ok = 0;
    void* library = sysLoadLibrary(scratch, dll);
    if (library)
    {
        RcloneInitializeProc* initialize = (RcloneInitializeProc*)sysGetLibraryProc(library, "RcloneInitialize");
        g_Rclone.rpc = (RcloneRpcProc*)sysGetLibraryProc(library, "RcloneRPC");
        g_Rclone.freeString = (RcloneFreeStringProc*)sysGetLibraryProc(library, "RcloneFreeString");
        if (initialize && g_Rclone.rpc && g_Rclone.freeString)
        {
            ok = rcSetPaths(scratch, exeDirectory);
        }
        else
        {
            LogError("rclone: librclone.dll lacks the Rclone* exports");
        }
        if (ok)
        {
            initialize();
        }
    }
    else
    {
        LogError("rclone: can't load %.*s", (int)dll.size, (char*)dll.data);
    }
    if (!ok)
    {
        // NOTE: So a stray rcCall after a failed rcInit breaks into the debugger instead of calling a half-set-up rclone.
        memset(&g_Rclone, 0, sizeof(g_Rclone));
    }
    mmStackRewind(scratch, mark);
    return ok;
}

i32 rcCall(MemoryStack* stack, const char* method, const char* input, Str8* output)
{
    Assert(g_Rclone.rpc);
    RcloneRpcResult result = g_Rclone.rpc((char*)method, (char*)input);
    uptr size = strlen(result.output);
    output->data = mmStackPush(stack, size);
    output->size = 0;
    if (output->data)
    {
        memcpy(output->data, result.output, size);
        output->size = size;
    }
    g_Rclone.freeString(result.output);
    return result.status;
}
