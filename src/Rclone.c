#include "Rclone.h"
#include "Platform.h"
#include "Strings.h"
#include "Utf8.h"

#include <ctype.h>
#include <string.h>

#include <stb/stb_sprintf.h>

static RcloneLibrary g_Rclone;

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

// A JSON reader for rclone's replies: just enough to walk objects and arrays, skip what we don't use, and read
// strings, integers and booleans. Bad JSON sets failed and moves to the end, so every loop over it stops.
typedef struct RcJson
{
    const u8* at;
    const u8* end;
    b32 failed;
} RcJson;

static void rcJsonFail(RcJson* json)
{
    json->failed = 1;
    json->at = json->end;
}

// NOTE: The next character past whitespace, 0 at the end.
static u8 rcJsonPeek(RcJson* json)
{
    while (json->at < json->end && (*json->at == ' ' || *json->at == '\t' || *json->at == '\n' || *json->at == '\r'))
    {
        json->at += 1;
    }
    if (json->at == json->end)
    {
        return 0;
    }
    return *json->at;
}

static b32 rcJsonAccept(RcJson* json, u8 c)
{
    if (rcJsonPeek(json) != c)
    {
        return 0;
    }
    json->at += 1;
    return 1;
}

static void rcJsonExpect(RcJson* json, u8 c)
{
    if (!rcJsonAccept(json, c))
    {
        rcJsonFail(json);
    }
}

// NOTE: A string's bytes between the quotes, escapes left in. A '\' is always followed by a byte of the string.
static Str8 rcJsonRawString(RcJson* json)
{
    Str8 result = {0};
    if (!rcJsonAccept(json, '"'))
    {
        rcJsonFail(json);
        return result;
    }
    const u8* start = json->at;
    while (json->at < json->end && *json->at != '"')
    {
        if (*json->at == '\\' && json->at + 1 < json->end)
        {
            json->at += 1;
        }
        json->at += 1;
    }
    if (json->at == json->end)
    {
        rcJsonFail(json);
        return result;
    }
    result.data = (u8*)start;
    result.size = (uptr)(json->at - start);
    json->at += 1;
    return result;
}

static b32 rcJsonKeyIs(Str8 key, const char* name)
{
    uptr size = strlen(name);
    return key.size == size && memcmp(key.data, name, size) == 0;
}

// NOTE: Steps through an object's members. First call with the reader at '{', then after each member's value, which
// the caller reads or skips. Returns 0 past the closing '}', or on bad JSON.
static b32 rcJsonNextMember(RcJson* json, Str8* key)
{
    if (rcJsonAccept(json, '{'))
    {
        if (rcJsonAccept(json, '}'))
        {
            return 0;
        }
    }
    else if (!rcJsonAccept(json, ','))
    {
        rcJsonExpect(json, '}');
        return 0;
    }
    *key = rcJsonRawString(json);
    rcJsonExpect(json, ':');
    return !json->failed;
}

// NOTE: The same for an array's items, from '['.
static b32 rcJsonNextItem(RcJson* json)
{
    if (rcJsonAccept(json, '['))
    {
        if (rcJsonAccept(json, ']'))
        {
            return 0;
        }
    }
    else if (!rcJsonAccept(json, ','))
    {
        rcJsonExpect(json, ']');
        return 0;
    }
    return !json->failed;
}

static void rcJsonSkipValue(RcJson* json)
{
    u8 c = rcJsonPeek(json);
    if (c == '"')
    {
        rcJsonRawString(json);
    }
    else if (c == '{')
    {
        Str8 key = {0};
        while (rcJsonNextMember(json, &key))
        {
            rcJsonSkipValue(json);
        }
    }
    else if (c == '[')
    {
        while (rcJsonNextItem(json))
        {
            rcJsonSkipValue(json);
        }
    }
    else
    {
        // NOTE: A number, true, false or null.
        const u8* start = json->at;
        while (json->at < json->end && (isalnum(*json->at) || *json->at == '-' || *json->at == '+' || *json->at == '.'))
        {
            json->at += 1;
        }
        if (json->at == start)
        {
            rcJsonFail(json);
        }
    }
}

static b32 rcJsonBool(RcJson* json)
{
    rcJsonPeek(json);
    b32 result = json->end - json->at >= 4 && memcmp(json->at, "true", 4) == 0;
    rcJsonSkipValue(json);
    return result;
}

// NOTE: An integer; anything else fails.
static i64 rcJsonInteger(RcJson* json)
{
    rcJsonPeek(json);
    b32 negative = rcJsonAccept(json, '-');
    const u8* start = json->at;
    i64 result = 0;
    while (json->at < json->end && *json->at >= '0' && *json->at <= '9')
    {
        result = result * 10 + (*json->at - '0');
        json->at += 1;
    }
    if (json->at == start)
    {
        rcJsonFail(json);
    }
    return negative ? -result : result;
}

static u32 rcJsonHex4(Str8 raw, uptr at)
{
    u32 result = 0;
    for (uptr i = at; i < at + 4; i += 1)
    {
        i32 digit = i < raw.size ? str32HexDigit(raw.data[i]) : -1;
        if (digit < 0)
        {
            return 0xFFFFFFFF;
        }
        result = result * 16 + (u32)digit;
    }
    return result;
}

// NOTE: The raw byte count bounds the decoded codepoint count. Go writes <, > and & as \u escapes.
static Str32 rcJsonString(MemoryStack* stack, RcJson* json)
{
    Str8 raw = rcJsonRawString(json);
    Str32 result = {0};
    if (!raw.size)
    {
        return result;
    }
    u32* out = mmStackPushAligned(stack, raw.size * sizeof(u32), _Alignof(u32));
    if (!out)
    {
        rcJsonFail(json);
        return result;
    }
    uptr size = 0;
    for (uptr at = 0; at < raw.size;)
    {
        if (raw.data[at] != '\\')
        {
            out[size] = utf8Decode(raw, &at);
            size += 1;
            continue;
        }
        at += 1;
        u8 escape = raw.data[at];
        at += 1;
        // NOTE: The one-character escapes, and what each stands for.
        static const char escapes[] = "\"\\/bfnrt";
        static const char meanings[] = "\"\\/\b\f\n\r\t";
        const char* found = escape ? strchr(escapes, escape) : 0;
        if (found)
        {
            out[size] = (u8)meanings[found - escapes];
            size += 1;
            continue;
        }
        u32 codepoint = escape == 'u' ? rcJsonHex4(raw, at) : 0xFFFFFFFF;
        if (codepoint == 0xFFFFFFFF)
        {
            rcJsonFail(json);
            return result;
        }
        at += 4;
        if (codepoint >= 0xD800 && codepoint < 0xDC00 &&
            at + 1 < raw.size && raw.data[at] == '\\' && raw.data[at + 1] == 'u')
        {
            u32 low = rcJsonHex4(raw, at + 2);
            if (low >= 0xDC00 && low < 0xE000)
            {
                codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
                at += 6;
            }
        }
        out[size] = codepoint >= 0xD800 && codepoint < 0xE000 ? UTF8_REPLACEMENT : codepoint;
        size += 1;
    }
    result.data = out;
    result.size = size;
    return result;
}

static void rcJsonFiles(MemoryStack* stack, RcJson* json, RcloneListJob* job)
{
    if (rcJsonPeek(json) != '[')
    {
        rcJsonSkipValue(json);
        return;
    }
    // NOTE: Count first, so the files are one array; their paths go on the stack after it.
    RcJson counter = *json;
    u32 count = 0;
    while (rcJsonNextItem(&counter))
    {
        rcJsonSkipValue(&counter);
        count += 1;
    }
    job->files = mmStackPushAligned(stack, count * sizeof(RcloneFile), _Alignof(RcloneFile));
    if (counter.failed || (count && !job->files))
    {
        rcJsonFail(json);
        return;
    }
    // NOTE: From 0, in case a reply had two "list"s: the last one wins.
    job->fileCount = 0;
    while (rcJsonNextItem(json))
    {
        RcloneFile file = {0};
        Str8 key = {0};
        while (rcJsonNextMember(json, &key))
        {
            if (rcJsonKeyIs(key, "Path"))
            {
                file.path = rcJsonString(stack, json);
            }
            else if (rcJsonKeyIs(key, "Size"))
            {
                file.size = rcJsonInteger(json);
            }
            else
            {
                rcJsonSkipValue(json);
            }
        }
        job->files[job->fileCount] = file;
        job->fileCount += 1;
    }
}

// NOTE: Reads an operations/list start reply ({"jobid": N}), a job/status reply, or an rc error ({"error": ...}) into
// job. Returns 0 on bad JSON.
static b32 rcParseListReply(MemoryStack* stack, Str8 reply, RcloneListJob* job, b32* success)
{
    RcJson json =
    {
        .at = reply.data,
        .end = reply.data + reply.size,
    };
    if (rcJsonPeek(&json) != '{')
    {
        return 0;
    }
    *success = 0;
    Str8 key = {0};
    while (rcJsonNextMember(&json, &key))
    {
        if (rcJsonKeyIs(key, "jobid"))
        {
            job->id = rcJsonInteger(&json);
        }
        else if (rcJsonKeyIs(key, "finished"))
        {
            job->finished = rcJsonBool(&json);
        }
        else if (rcJsonKeyIs(key, "success"))
        {
            *success = rcJsonBool(&json);
        }
        else if (rcJsonKeyIs(key, "error"))
        {
            job->error = rcJsonString(stack, &json);
        }
        else if (rcJsonKeyIs(key, "output") && rcJsonPeek(&json) == '{')
        {
            Str8 outputKey = {0};
            while (rcJsonNextMember(&json, &outputKey))
            {
                if (rcJsonKeyIs(outputKey, "list"))
                {
                    rcJsonFiles(stack, &json, job);
                }
                else
                {
                    rcJsonSkipValue(&json);
                }
            }
        }
        else
        {
            rcJsonSkipValue(&json);
        }
    }
    return !json.failed && rcJsonPeek(&json) == 0;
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

void rcListStart(MemoryStack* scratch, MemoryStack* stack, Str8 fs, RcloneListJob* job)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    char head[] = "{\"fs\": \"";
    // NOTE: _config holds for this job only. With rclone's 10 retries and 1 minute connect timeout, a wrong or
    // unreachable endpoint shows "Loading..." for minutes (220 s for a refused connection); with these, 7 s.
    char tail[] = "\", \"remote\": \"\", \"opt\": {\"recurse\": true, \"filesOnly\": true, \"noModTime\": true, "
                  "\"noMimeType\": true}, \"_async\": true, \"_config\": {\"LowLevelRetries\": 3, \"ConnectTimeout\": \"10s\"}}";
    char* input = mmStackPush(scratch, sizeof(head) + 2 * fs.size + sizeof(tail));
    RcloneListJob none = {0};
    *job = none;
    if (!input)
    {
        job->finished = 1;
        job->error = Str32Lit("rclone: out of memory");
        return;
    }
    char* at = input;
    memcpy(at, head, sizeof(head) - 1);
    at += sizeof(head) - 1;
    at = rcJsonEscape(at, fs.data, fs.size);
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
