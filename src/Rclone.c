#include "Rclone.h"
#include "Json.h"
#include "Platform.h"
#include "Utf8.h"

#include <stdlib.h>
#include <string.h>

#include <stb/stb_sprintf.h>

static RcloneLibrary g_Rclone;

// NOTE: The most bytes rcJsonEscape writes for one input byte: a control character becomes \u00XX.
#define RC_JSON_ESCAPED_MAX 6

static char* rcJsonEscape(char* at, const u8* s, uptr size)
{
    static const char HEX_DIGITS[] = "0123456789abcdef";
    for (uptr i = 0; i < size; i += 1)
    {
        if (s[i] < 0x20)
        {
            memcpy(at, "\\u00", 4);
            at[4] = HEX_DIGITS[s[i] >> 4];
            at[5] = HEX_DIGITS[s[i] & 15];
            at += 6;
            continue;
        }
        if (s[i] == '\\' || s[i] == '"')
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
    // NOTE: 9: {" and ": " and "} around the key and path, and the terminator.
    char* result = mmStackPush(stack, keySize + RC_JSON_ESCAPED_MAX * (exeDirectory.size + fileSize) + 9);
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

b32 rcInit(MemoryStack* scratch, const RcloneLibrary* library, Str8 exeDirectory)
{
    g_Rclone = *library;
    MemoryStackMark mark = mmStackGetMark(scratch);
    b32 ok = rcSetPaths(scratch, exeDirectory);
    if (ok)
    {
        g_Rclone.initialize();
    }
    else
    {
        RcloneLibrary none = {0};
        g_Rclone = none;
    }
    mmStackRewind(scratch, mark);
    return ok;
}

static void rcCopyOutput(MemoryStack* stack, const char* text, Str8* output)
{
    uptr size = strlen(text);
    output->data = mmStackPush(stack, size);
    output->size = 0;
    if (output->data)
    {
        memcpy(output->data, text, size);
        output->size = size;
    }
}

i32 rcCall(MemoryStack* stack, const char* method, const char* input, Str8* output)
{
    if (!g_Rclone.rpc)
    {
        // NOTE: Shaped like rclone's own error replies, so callers show it the same way.
        rcCopyOutput(stack, "{\"error\": \"rclone didn't start, see the log next to the exe\"}", output);
        return 0;
    }
    RcloneRpcResult result = g_Rclone.rpc((char*)method, (char*)input);
    rcCopyOutput(stack, result.output, output);
    g_Rclone.freeString(result.output);
    return result.status;
}

static void rcReverseFiles(RcloneFile* files, u32 count)
{
    for (u32 i = 0; i < count / 2; i += 1)
    {
        RcloneFile file = files[i];
        files[i] = files[count - 1 - i];
        files[count - 1 - i] = file;
    }
}

static void rcParseFileList(MemoryStack* stack, JsonReader* json, RcloneListJob* job)
{
    if (jsonPeek(json) != '[')
    {
        jsonSkipValue(json);
        return;
    }
    // NOTE: Count first, so the files are one array; their paths go on the stack after it.
    JsonReader counter = *json;
    u32 count = 0;
    while (jsonNextItem(&counter))
    {
        jsonSkipValue(&counter);
        count += 1;
    }
    job->files = mmStackPushAligned(stack, count * sizeof(RcloneFile), _Alignof(RcloneFile));
    if (counter.failed || (count && !job->files))
    {
        jsonFail(json);
        return;
    }
    u32 dirs = 0;
    u32 files = count;
    while (jsonNextItem(json))
    {
        RcloneFile file = {0};
        Str8 key = {0};
        while (jsonNextMember(json, &key))
        {
            if (jsonKeyIs(key, "Path"))
            {
                file.path = jsonString(stack, json);
            }
            else if (jsonKeyIs(key, "Name"))
            {
                file.name = jsonString(stack, json);
            }
            else if (jsonKeyIs(key, "IsDir"))
            {
                file.isDir = jsonBool(json);
            }
            else if (jsonKeyIs(key, "Size"))
            {
                file.size = jsonInteger(json);
            }
            else
            {
                jsonSkipValue(json);
            }
        }
        if (file.isDir)
        {
            job->files[dirs++] = file;
        }
        else
        {
            job->files[--files] = file;
        }
    }
    // NOTE: Files filled from the end. Reverse that group to restore rclone's order.
    if (count)
    {
        rcReverseFiles(job->files + files, count - files);
    }
    job->fileCount = count;
}

// NOTE: Reads an operations/list start reply ({"jobid": N}), a job/status reply, or an rc error ({"error": ...}) into
// job. Returns 0 on bad JSON.
static b32 rcParseListReply(MemoryStack* stack, Str8 reply, RcloneListJob* job, b32* success)
{
    JsonReader json =
    {
        .at = reply.data,
        .end = reply.data + reply.size,
    };
    if (jsonPeek(&json) != '{')
    {
        return 0;
    }
    *success = 0;
    Str8 key = {0};
    while (jsonNextMember(&json, &key))
    {
        if (jsonKeyIs(key, "jobid"))
        {
            job->id = jsonInteger(&json);
        }
        else if (jsonKeyIs(key, "finished"))
        {
            job->finished = jsonBool(&json);
        }
        else if (jsonKeyIs(key, "success"))
        {
            *success = jsonBool(&json);
        }
        else if (jsonKeyIs(key, "error"))
        {
            job->error = jsonString(stack, &json);
        }
        else if (jsonKeyIs(key, "output") && jsonPeek(&json) == '{')
        {
            Str8 outputKey = {0};
            while (jsonNextMember(&json, &outputKey))
            {
                if (jsonKeyIs(outputKey, "list"))
                {
                    rcParseFileList(stack, &json, job);
                }
                else
                {
                    jsonSkipValue(&json);
                }
            }
        }
        else
        {
            jsonSkipValue(&json);
        }
    }
    return !json.failed && jsonPeek(&json) == 0;
}

// NOTE: Rewinds scratch; the files or error stay on stack. A reply that isn't 200, or a finished job that didn't
// succeed, finishes the job with an error.
static void rcListReply(MemoryStack* scratch, MemoryStack* stack, MemoryStackMark mark, i32 status, Str8 reply, RcloneListJob* job)
{
    MemoryStackMark stackMark = mmStackGetMark(stack);
    RcloneListJob parsed = *job;
    b32 success = 0;
    b32 ok = rcParseListReply(stack, reply, &parsed, &success);
    if (status == 200 && ok && !(parsed.finished && !success))
    {
        *job = parsed;
    }
    else
    {
        Str32 error = parsed.error;
        if (!ok)
        {
            mmStackRewind(stack, stackMark);
            error = Str32Lit("rclone: can't read its reply");
        }
        else if (!error.size)
        {
            error = Str32Lit("rclone: the listing failed with no error message");
        }
        job->finished = 1;
        job->error = error;
        job->files = 0;
        job->fileCount = 0;
    }
    mmStackRewind(scratch, mark);
}

void rcListStart(MemoryStack* scratch, MemoryStack* stack, Str8 fs, Str32 remote, RcloneListJob* job)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    char head[] = "{\"fs\": \"";
    // NOTE: _config holds for this job only. With rclone's 10 retries and 1 minute connect timeout, a wrong or
    // unreachable endpoint shows "Loading..." for minutes (220 s for a refused connection); with these, 7 s.
    char middle[] = "\", \"remote\": \"";
    char tail[] = "\", \"opt\": {\"noModTime\": true, "
                  "\"noMimeType\": true}, \"_async\": true, \"_config\": {\"LowLevelRetries\": 3, \"ConnectTimeout\": \"10s\"}}";
    Str8 remoteUtf8 = utf8FromStr32(scratch, remote);
    char* input = mmStackPush(scratch, sizeof(head) + sizeof(middle) + sizeof(tail) + RC_JSON_ESCAPED_MAX * (fs.size + remoteUtf8.size));
    RcloneListJob none = {0};
    *job = none;
    if (!input || (remote.size && !remoteUtf8.size))
    {
        job->finished = 1;
        job->error = Str32Lit("rclone: out of memory");
        mmStackRewind(scratch, mark);
        return;
    }
    char* at = input;
    memcpy(at, head, sizeof(head) - 1);
    at += sizeof(head) - 1;
    at = rcJsonEscape(at, fs.data, fs.size);
    memcpy(at, middle, sizeof(middle) - 1);
    at += sizeof(middle) - 1;
    at = rcJsonEscape(at, remoteUtf8.data, remoteUtf8.size);
    memcpy(at, tail, sizeof(tail));
    Str8 reply = {0};
    i32 status = rcCall(scratch, "operations/list", input, &reply);
    rcListReply(scratch, stack, mark, status, reply, job);
}

void rcListPoll(MemoryStack* scratch, MemoryStack* stack, RcloneListJob* job)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    char input[64];
    stbsp_snprintf(input, sizeof(input), "{\"jobid\": %lld}", (long long)job->id);
    Str8 reply = {0};
    i32 status = rcCall(scratch, "job/status", input, &reply);
    rcListReply(scratch, stack, mark, status, reply, job);
}

void rcJobStop(MemoryStack* scratch, i64 id)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    char input[64];
    stbsp_snprintf(input, sizeof(input), "{\"jobid\": %lld}", (long long)id);
    Str8 reply = {0};
    rcCall(scratch, "job/stop", input, &reply);
    mmStackRewind(scratch, mark);
}

static u32 rcFoldCase(u32 c)
{
    if (c >= 'A' && c <= 'Z')
    {
        return c - 'A' + 'a';
    }
    return c;
}

// NOTE: Case is only a tie-break, so "a" and "B" sort as a, B, and "B" goes before "b".
// TODO: Fold case beyond ASCII.
static i32 rcCompareNames(Str32 a, Str32 b)
{
    uptr size = a.size < b.size ? a.size : b.size;
    for (uptr i = 0; i < size; i += 1)
    {
        u32 x = rcFoldCase(a.data[i]);
        u32 y = rcFoldCase(b.data[i]);
        if (x != y)
        {
            return x < y ? -1 : 1;
        }
    }
    if (a.size != b.size)
    {
        return a.size < b.size ? -1 : 1;
    }
    for (uptr i = 0; i < size; i += 1)
    {
        if (a.data[i] != b.data[i])
        {
            return a.data[i] < b.data[i] ? -1 : 1;
        }
    }
    return 0;
}

static int rcCompareByName(const void* a, const void* b)
{
    const RcloneFile* x = a;
    const RcloneFile* y = b;
    return rcCompareNames(x->name, y->name);
}

static int rcCompareBySize(const void* a, const void* b)
{
    const RcloneFile* x = a;
    const RcloneFile* y = b;
    if (x->size != y->size)
    {
        return x->size < y->size ? -1 : 1;
    }
    return rcCompareNames(x->name, y->name);
}

void rcSortFiles(RcloneFile* files, u32 count, RcloneSort sort)
{
    if (!count)
    {
        return;
    }
    u32 dirCount = 0;
    while (dirCount < count && files[dirCount].isDir)
    {
        dirCount += 1;
    }
    RcloneFile* rest = files + dirCount;
    u32 restCount = count - dirCount;
    b32 bySize = sort == RcloneSort_SizeAscending || sort == RcloneSort_SizeDescending;
    qsort(files, dirCount, sizeof(RcloneFile), rcCompareByName);
    qsort(rest, restCount, sizeof(RcloneFile), bySize ? rcCompareBySize : rcCompareByName);
    if (sort == RcloneSort_NameDescending)
    {
        rcReverseFiles(files, dirCount);
    }
    if (sort == RcloneSort_NameDescending || sort == RcloneSort_SizeDescending)
    {
        rcReverseFiles(rest, restCount);
    }
}
