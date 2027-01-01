#define MM_SCOPE_NAME "Rclone"

#include "Rclone.h"
#include "Json.h"
#include "Platform.h"
#include "Strings.h"
#include "Utf8.h"

#include <string.h>

#include <stb/stb_sprintf.h>

static RcloneLibrary g_Rclone;

#define RC_MAX_INPUT_VALUE_COUNT 8
#define RC_STATUS_OK 200

// NOTE: An S3 fs as a JSON object of backend options, its values between these parts: endpoint, region, access key
// id, secret.
#define RC_S3_FS_START "{\"type\": \"s3\", \"provider\": \"Other\", \"env_auth\": \"false\", \"endpoint\": \""
#define RC_S3_FS_REGION "\", \"region\": \""
#define RC_S3_FS_ACCESS_KEY_ID "\", \"access_key_id\": \""
#define RC_S3_FS_SECRET_ACCESS_KEY "\", \"secret_access_key\": \""
// NOTE: A local fs, its folder after it. Raw: rclone replaces characters Windows doesn't allow in names with similar ones, and
// back, so a file on disk that has one of those would get another name in S3.
#define RC_LOCAL_FS_START "\":local,encoding=Raw:"
// NOTE: _config for a job: fewer retries and a shorter connect timeout than rclone's (rcListStart says why).
#define RC_RETRY_CONFIG "\"LowLevelRetries\": 3, \"ConnectTimeout\": \"10s\""
#define RC_TREE_LIST_END "\", \"opt\": {\"recurse\": true, \"noModTime\": true, \"noMimeType\": true}, \"_async\": true, \"_config\": {" RC_RETRY_CONFIG "}}"
#define RC_COPY_END "\", \"_async\": true, \"_config\": {" RC_RETRY_CONFIG

// NOTE: IgnoreTimes: rclone leaves out a file of the same size and time, and a changed VeraCrypt container has both.
static const char* const RC_COPY_ENDS[RcloneExisting_Count] =
{
    [RcloneExisting_Overwrite] = RC_COPY_END ", \"IgnoreTimes\": true}}",
    [RcloneExisting_Skip] = RC_COPY_END ", \"IgnoreExisting\": true}}",
    [RcloneExisting_Fail] = RC_COPY_END ", \"Immutable\": true}}",
};

// Returns {"<key>": "<exeDirectory + file>"} as JSON, or 0 when the stack is full.
static char* rcBuildPathJson(MemoryStack* stack, const char* key, Str8 exeDirectory, const char* file)
{
    uptr keySize = strlen(key);
    uptr fileSize = strlen(file);
    // NOTE: 9: {" and ": " and "} around the key and path, and the terminator.
    char* result = mmStackPush(stack, keySize + JSON_ESCAPED_MAX * (exeDirectory.size + fileSize) + 9);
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
    at = jsonEscape(at, exeDirectory.data, exeDirectory.size);
    at = jsonEscape(at, (const u8*)file, fileSize);
    memcpy(at, "\"}", 3);
    return result;
}

// NOTE: Both calls run before RcloneInitialize, which loads the config and opens the log file.
static b32 rcSetPaths(MemoryStack* scratch, Str8 exeDirectory)
{
    char* config = rcBuildPathJson(scratch, "path", exeDirectory, "rclone.conf");
    char* log = rcBuildPathJson(scratch, "File", exeDirectory, "rclone.log");
    if (!config || !log)
    {
        LogError("rclone: out of memory");
        return 0;
    }

    Str8 output = {0};
    i32 status = rcCall(scratch, "config/setpath", config, &output);
    if (status != RC_STATUS_OK)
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
    status = rcCall(scratch, "options/set", options, &output);
    if (status != RC_STATUS_OK)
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
    b32 isStarted = rcSetPaths(scratch, exeDirectory);
    if (isStarted)
    {
        g_Rclone.initialize();
    }
    else
    {
        RcloneLibrary none = {0};
        g_Rclone = none;
    }

    mmStackRewind(scratch, mark);
    return isStarted;
}

static void rcCopyOutput(MemoryStack* stack, const char* text, Str8* output)
{
    uptr size = strlen(text);
    if (size > Kilobytes(1))
    {
        mmStackGetMarkNamed(stack, "reply buffer");
    }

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

// NOTE: "2026-12-01T10:14:05.123Z" to Unix seconds, read up to the seconds; the fraction and a Z go. 0 when it isn't
// that shape. The days are Howard Hinnant's days_from_civil: years start on March 1, so the leap day ends a year.
static i64 rcParseTime(Str32 text)
{
    static const char SHAPE[] = "0000-00-00T00:00:00";
    if (text.size < sizeof(SHAPE) - 1)
    {
        return 0;
    }

    i64 numbers[6] = {0};
    u32 numberIndex = 0;
    for (uptr i = 0; i < sizeof(SHAPE) - 1; i += 1)
    {
        u32 character = text.data[i];
        if (SHAPE[i] != '0')
        {
            if (character != (u32)SHAPE[i])
            {
                return 0;
            }
            numberIndex += 1;
        }
        else if (character >= '0' && character <= '9')
        {
            numbers[numberIndex] = numbers[numberIndex] * 10 + (character - '0');
        }
        else
        {
            return 0;
        }
    }

    static const i64 YEARS_PER_ERA = 400; // NOTE: The Gregorian calendar repeats every 400 years.
    static const i64 DAYS_PER_ERA = 146097;
    static const i64 DAYS_FROM_ERA_START_TO_1970 = 719468; // NOTE: From 0000-03-01 to 1970-01-01.
    static const i64 SECONDS_PER_DAY = 86400;
    static const i64 SECONDS_PER_HOUR = 3600;
    static const i64 SECONDS_PER_MINUTE = 60;

    i64 month = numbers[1];
    i64 year = numbers[0] - (month <= 2);
    i64 era = year / YEARS_PER_ERA;
    i64 yearOfEra = year - era * YEARS_PER_ERA;

    // NOTE: Days before the month in a March-based year: 31 or 30 days, in the 153-days-per-5-months pattern.
    i64 dayOfYear = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + numbers[2] - 1;
    i64 dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    i64 daysSinceEpoch = era * DAYS_PER_ERA + dayOfEra - DAYS_FROM_ERA_START_TO_1970;
    return daysSinceEpoch * SECONDS_PER_DAY + numbers[3] * SECONDS_PER_HOUR + numbers[4] * SECONDS_PER_MINUTE + numbers[5];
}

// NOTE: As rcParseTime, but in 100 ns, with the fraction and a "+02:00" at the end: "2026-12-01T10:14:05.1234567-08:00".
static i64 rcParseExactTime(Str32 text)
{
    static const i64 TICKS_PER_SECOND = 10000000;
    static const i64 TICKS_PER_MINUTE = 600000000;
    static const i64 MINUTES_PER_HOUR = 60;
    uptr at = sizeof("0000-00-00T00:00:00") - 1;
    if (text.size < at)
    {
        return 0;
    }

    i64 ticks = rcParseTime(text) * TICKS_PER_SECOND;
    if (at < text.size && text.data[at] == '.')
    {
        i64 digitTicks = TICKS_PER_SECOND / 10;
        at += 1;
        while (at < text.size && text.data[at] >= '0' && text.data[at] <= '9')
        {
            ticks += (text.data[at] - '0') * digitTicks;
            digitTicks /= 10;
            at += 1;
        }
    }

    if (text.size - at == sizeof("+00:00") - 1)
    {
        const u32* timeZoneText = text.data + at;
        i64 hours = ((i64)timeZoneText[1] - '0') * 10 + ((i64)timeZoneText[2] - '0');
        i64 minutes = ((i64)timeZoneText[4] - '0') * 10 + ((i64)timeZoneText[5] - '0');
        i64 minutesFromUtc = hours * MINUTES_PER_HOUR + minutes;
        ticks += (timeZoneText[0] == '-' ? minutesFromUtc : -minutesFromUtc) * TICKS_PER_MINUTE;
    }
    return ticks;
}

// NOTE: operations/stat's Metadata. mtime is there only when rclone uploaded the object, btime is S3's LastModified.
static void rcParseFileTimes(MemoryStack* scratch, JsonReader* json, RcloneFile* file)
{
    Str8 key = {0};
    while (jsonNextMember(json, &key))
    {
        MemoryStackMark mark = mmStackGetMark(scratch);
        if (jsonKeyIs(key, "btime"))
        {
            Str32 text = jsonReadString(scratch, json);
            file->uploadTimeSeconds = rcParseTime(text);
        }
        else if (jsonKeyIs(key, "mtime"))
        {
            Str32 text = jsonReadString(scratch, json);
            file->storedModifiedTime100ns = rcParseExactTime(text);
        }
        else
        {
            jsonSkipValue(json);
        }

        mmStackRewind(scratch, mark);
    }
}

static RcloneFile rcParseFile(MemoryStack* stack, JsonReader* json)
{
    RcloneFile file = {0};
    Str8 key = {0};
    while (jsonNextMember(json, &key))
    {
        if (jsonKeyIs(key, "Path"))
        {
            file.path = jsonReadString(stack, json);
        }
        else if (jsonKeyIs(key, "Name"))
        {
            file.name = jsonReadString(stack, json);
        }
        else if (jsonKeyIs(key, "IsDir"))
        {
            file.isDir = jsonReadBool(json);
        }
        else if (jsonKeyIs(key, "Size"))
        {
            file.size = jsonReadInteger(json);
        }
        else if (jsonKeyIs(key, "ModTime"))
        {
            MemoryStackMark mark = mmStackGetMark(stack);
            Str32 text = jsonReadString(stack, json);
            file.modifiedTimeSeconds = rcParseTime(text);
            file.modifiedTime100ns = rcParseExactTime(text);
            mmStackRewind(stack, mark);
        }
        else if (jsonKeyIs(key, "Metadata"))
        {
            rcParseFileTimes(stack, json, &file);
        }
        else
        {
            jsonSkipValue(json);
        }
    }
    return file;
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
    if (counter.hasFailed || (count && !job->files))
    {
        jsonFail(json);
        return;
    }

    u32 dirCount = 0;
    u32 firstFileIndex = count;
    while (jsonNextItem(json))
    {
        RcloneFile file = rcParseFile(stack, json);
        if (file.isDir)
        {
            job->files[dirCount++] = file;
        }
        else
        {
            job->files[--firstFileIndex] = file;
        }
    }

    // NOTE: Files filled from the end. Reverse that group to restore rclone's order.
    for (u32 i = 0; i < (count - firstFileIndex) / 2; i += 1)
    {
        RcloneFile file = job->files[firstFileIndex + i];
        job->files[firstFileIndex + i] = job->files[count - 1 - i];
        job->files[count - 1 - i] = file;
    }

    job->fileCount = count;
}

// NOTE: operations/stat's item: null when the object isn't there.
static void rcParseStatItem(MemoryStack* stack, JsonReader* json, RcloneListJob* job)
{
    if (jsonPeek(json) != '{')
    {
        jsonSkipValue(json);
        return;
    }

    job->files = mmStackPushAligned(stack, sizeof(RcloneFile), _Alignof(RcloneFile));
    if (!job->files)
    {
        jsonFail(json);
        return;
    }

    job->files[0] = rcParseFile(stack, json);
    job->fileCount = 1;
}

// NOTE: Reads a job's start reply ({"jobid": N}), a job/status reply, or an rc error ({"error": ...}) into job; a
// listing's files from output.list or a single one from output.item. Returns 0 on bad JSON.
static b32 rcParseJobReply(MemoryStack* stack, Str8 reply, RcloneListJob* job, b32* isSuccessful)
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

    *isSuccessful = 0;
    Str8 key = {0};
    while (jsonNextMember(&json, &key))
    {
        if (jsonKeyIs(key, "jobid"))
        {
            job->id = jsonReadInteger(&json);
        }
        else if (jsonKeyIs(key, "finished"))
        {
            job->isFinished = jsonReadBool(&json);
        }
        else if (jsonKeyIs(key, "success"))
        {
            *isSuccessful = jsonReadBool(&json);
        }
        else if (jsonKeyIs(key, "error"))
        {
            job->error = jsonReadString(stack, &json);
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
                else if (jsonKeyIs(outputKey, "item"))
                {
                    rcParseStatItem(stack, &json, job);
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

    jsonPeek(&json);
    return !json.hasFailed && json.at == json.end;
}

b32 rcHasEmptyPathPart(Str32 path)
{
    b32 isAfterSlash = 1;
    for (uptr i = 0; i < path.size; i += 1)
    {
        b32 isSlash = path.data[i] == '/';
        if (isSlash && isAfterSlash)
        {
            return 1;
        }
        isAfterSlash = isSlash;
    }
    return path.size && isAfterSlash;
}

// NOTE: An S3 key such as "a//x.txt" is listed as a folder without a name, "bucket/a/", or as "bucket/a//x.txt". rclone
// trims such a folder's path to its parent, so the app would work on the wrong folder. Returns 0 and sets job's error.
static b32 rcCheckListedPaths(MemoryStack* stack, RcloneListJob* job)
{
    for (u32 i = 0; i < job->fileCount; i += 1)
    {
        Str32 path = job->files[i].path;
        b32 hasEmptyPart = rcHasEmptyPathPart(path);
        if (hasEmptyPart)
        {
            Str32 errorStart = Str32Lit("S3 has a key with an empty folder name, which the app doesn't support: \"");
            Str32 errorWithPath = str32Concat(stack, errorStart, path);
            job->error = str32Concat(stack, errorWithPath, Str32Lit("\""));
            return 0;
        }
    }
    return 1;
}

// NOTE: The files or error stay on stack. A reply that isn't 200, or a finished job that didn't succeed, finishes the
// job with an error; so does a listing with an empty path part.
static void rcTakeListReply(MemoryStack* stack, i32 status, Str8 reply, RcloneListJob* job)
{
    MemoryStackMark stackMark = mmStackGetMarkNamed(stack, "file listing");
    RcloneListJob parsed = *job;
    b32 isSuccessful = 0;
    b32 isParsed = rcParseJobReply(stack, reply, &parsed, &isSuccessful);
    b32 isAccepted = status == RC_STATUS_OK && isParsed && !(parsed.isFinished && !isSuccessful);
    if (isAccepted)
    {
        isAccepted = rcCheckListedPaths(stack, &parsed);
    }

    if (isAccepted)
    {
        *job = parsed;
    }
    else
    {
        Str32 error = parsed.error;
        if (!isParsed)
        {
            mmStackRewind(stack, stackMark);
            error = Str32Lit("rclone: can't read its reply");
        }
        else if (!error.size)
        {
            error = Str32Lit("rclone: the call failed with no error message");
        }
        job->isFinished = 1;
        job->error = error;
        job->files = 0;
        job->fileCount = 0;
    }
}

// NOTE: The rc input parts[0] values[0] parts[1] ... values[valueCount - 1] parts[valueCount], each value converted to
// UTF-8 and JSON-escaped, on scratch with a terminator. 0 when scratch is full.
static char* rcBuildInput(MemoryStack* scratch, const char* const* parts, const Str32* values, u32 valueCount)
{
    Str8 valuesUtf8[RC_MAX_INPUT_VALUE_COUNT];
    Assert(valueCount <= ArrayCount(valuesUtf8));

    uptr inputSize = strlen(parts[valueCount]) + 1;
    for (u32 i = 0; i < valueCount; i += 1)
    {
        valuesUtf8[i] = utf8FromStr32(scratch, values[i]);
        if (values[i].size && !valuesUtf8[i].size)
        {
            return 0;
        }
        inputSize += strlen(parts[i]) + JSON_ESCAPED_MAX * valuesUtf8[i].size;
    }

    char* input = mmStackPush(scratch, inputSize);
    if (!input)
    {
        return 0;
    }

    char* at = input;
    for (u32 i = 0; i < valueCount; i += 1)
    {
        uptr partSize = strlen(parts[i]);
        memcpy(at, parts[i], partSize);
        at += partSize;
        at = jsonEscape(at, valuesUtf8[i].data, valuesUtf8[i].size);
    }

    strcpy(at, parts[valueCount]);
    return input;
}

static void rcListCallStart(MemoryStack* scratch, MemoryStack* stack, const char* method, const char* const* parts,
    const Str32* values, u32 valueCount, RcloneListJob* job)
{
    MemoryStackMark mark = mmStackGetMark(scratch);

    RcloneListJob none = {0};
    *job = none;
    char* input = rcBuildInput(scratch, parts, values, valueCount);
    if (!input)
    {
        job->isFinished = 1;
        job->error = Str32Lit("rclone: out of memory");
        mmStackRewind(scratch, mark);
        return;
    }

    Str8 reply = {0};
    i32 status = rcCall(scratch, method, input, &reply);
    rcTakeListReply(stack, status, reply, job);
    mmStackRewind(scratch, mark);
}

void rcListStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remote, RcloneListJob* job)
{
    // NOTE: The fs is a JSON object of backend options (rclone.org/rc, "Specifying remotes"): no config file and no
    // connection string quoting. UseServerModTime takes S3's LastModified from the listing; rclone's own mtime costs a
    // request per object. rclone keeps each remote with the _config of its first job and finds it by its options: the
    // description gives listings their own, else downloads would lose the files' modified times. With rclone's 10 retries
    // and 1 minute connect timeout, a wrong or unreachable endpoint shows "Loading..." for minutes (220 s for a refused
    // connection); with these, 7 s.
    static const char* const PARTS[] =
    {
        "{\"fs\": " RC_S3_FS_START,
        RC_S3_FS_REGION,
        RC_S3_FS_ACCESS_KEY_ID,
        RC_S3_FS_SECRET_ACCESS_KEY,
        "\", \"description\": \"listing\"}, \"remote\": \"",
        "\", \"opt\": {\"noMimeType\": true}, \"_async\": true, \"_config\": {" RC_RETRY_CONFIG ", \"UseServerModTime\": true}}",
    };
    Str32 values[] = {s3->endpoint, s3->region, s3->accessKeyId, s3->secretAccessKey, remote};
    rcListCallStart(scratch, stack, "operations/list", PARTS, values, ArrayCount(values), job);
}

void rcListRemoteTreeStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remote, RcloneListJob* job)
{
    static const char* const PARTS[] =
    {
        "{\"fs\": " RC_S3_FS_START,
        RC_S3_FS_REGION,
        RC_S3_FS_ACCESS_KEY_ID,
        RC_S3_FS_SECRET_ACCESS_KEY,
        "\"}, \"remote\": \"",
        RC_TREE_LIST_END,
    };
    Str32 values[] = {s3->endpoint, s3->region, s3->accessKeyId, s3->secretAccessKey, remote};
    rcListCallStart(scratch, stack, "operations/list", PARTS, values, ArrayCount(values), job);
}

void rcStatStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remote, RcloneListJob* job)
{
    // NOTE: metadata has both times. The item's own ModTime is the upload time when no other is stored.
    static const char* const PARTS[] =
    {
        "{\"fs\": " RC_S3_FS_START,
        RC_S3_FS_REGION,
        RC_S3_FS_ACCESS_KEY_ID,
        RC_S3_FS_SECRET_ACCESS_KEY,
        "\"}, \"remote\": \"",
        "\", \"opt\": {\"filesOnly\": true, \"metadata\": true, \"noMimeType\": true}, \"_async\": true, \"_config\": {" RC_RETRY_CONFIG "}}",
    };
    Str32 values[] = {s3->endpoint, s3->region, s3->accessKeyId, s3->secretAccessKey, remote};
    rcListCallStart(scratch, stack, "operations/stat", PARTS, values, ArrayCount(values), job);
}

void rcDeleteFileStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remote, RcloneListJob* job)
{
    static const char* const PARTS[] =
    {
        "{\"fs\": " RC_S3_FS_START,
        RC_S3_FS_REGION,
        RC_S3_FS_ACCESS_KEY_ID,
        RC_S3_FS_SECRET_ACCESS_KEY,
        "\"}, \"remote\": \"",
        "\", \"_async\": true, \"_config\": {" RC_RETRY_CONFIG "}}",
    };
    Str32 values[] = {s3->endpoint, s3->region, s3->accessKeyId, s3->secretAccessKey, remote};
    rcListCallStart(scratch, stack, "operations/deletefile", PARTS, values, ArrayCount(values), job);
}

void rcDeleteFolderStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remote, RcloneListJob* job)
{
    // NOTE: operations/delete takes no path, only an fs: the folder is its root. The "/" at the end: S3 can hold a file "a"
    // and a folder "a/" together, and without it rclone takes the file and refuses. Not operations/purge: on a versioned
    // bucket that erases the old versions too.
    static const char* const PARTS[] =
    {
        "{\"fs\": " RC_S3_FS_START,
        RC_S3_FS_REGION,
        RC_S3_FS_ACCESS_KEY_ID,
        RC_S3_FS_SECRET_ACCESS_KEY,
        "\", \"_root\": \"",
        "/\"}, \"_async\": true, \"_config\": {" RC_RETRY_CONFIG "}}",
    };
    Str32 values[] = {s3->endpoint, s3->region, s3->accessKeyId, s3->secretAccessKey, remote};
    rcListCallStart(scratch, stack, "operations/delete", PARTS, values, ArrayCount(values), job);
}

void rcListPoll(MemoryStack* scratch, MemoryStack* stack, RcloneListJob* job)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    char input[64];
    stbsp_snprintf(input, sizeof(input), "{\"jobid\": %lld}", (long long)job->id);

    Str8 reply = {0};
    i32 status = rcCall(scratch, "job/status", input, &reply);
    rcTakeListReply(stack, status, reply, job);

    // NOTE: Each job has its own stats group. rclone keeps 1000 and drops the oldest first, a running copy's among them.
    if (job->isFinished)
    {
        stbsp_snprintf(input, sizeof(input), "{\"group\": \"job/%lld\"}", (long long)job->id);
        rcCall(scratch, "core/stats-delete", input, &reply);
    }

    mmStackRewind(scratch, mark);
}

// NOTE: Splits C:\dir\name at its last separator: rclone's local fs is the folder, the name its remote. A folder keeps
// its trailing separator, so C:\ stays a drive root.
static void rcSplitLocalPath(Str32 localPath, Str32* folder, Str32* name)
{
    uptr nameStartIndex = localPath.size;
    while (nameStartIndex && localPath.data[nameStartIndex - 1] != '\\' && localPath.data[nameStartIndex - 1] != '/')
    {
        nameStartIndex -= 1;
    }

    folder->data = localPath.data;
    folder->size = nameStartIndex;
    name->data = localPath.data + nameStartIndex;
    name->size = localPath.size - nameStartIndex;
}

void rcListLocalTreeStart(MemoryStack* scratch, MemoryStack* stack, Str32 localPath, RcloneListJob* job)
{
    static const char* const PARTS[] =
    {
        ("{\"fs\": " RC_LOCAL_FS_START),
        "\", \"remote\": \"",
        "\", \"opt\": {\"recurse\": true, \"noMimeType\": true}, \"_async\": true}",
    };
    Str32 parentFolder = {0};
    Str32 name = {0};
    rcSplitLocalPath(localPath, &parentFolder, &name);

    Str32 values[] = {parentFolder, name};
    rcListCallStart(scratch, stack, "operations/list", PARTS, values, ArrayCount(values), job);
}

b32 rcMakeLocalFolder(MemoryStack* scratch, Str32 root, Str32 path)
{
    static const char* const PARTS[] =
    {
        ("{\"fs\": " RC_LOCAL_FS_START),
        "\", \"remote\": \"",
        "\"}",
    };
    MemoryStackMark mark = mmStackGetMark(scratch);

    Str32 values[] = {root, path};
    char* input = rcBuildInput(scratch, PARTS, values, ArrayCount(values));
    Str8 reply = Str8Lit("out of memory");
    b32 isMade = 0;
    if (input)
    {
        i32 status = rcCall(scratch, "operations/mkdir", input, &reply);
        isMade = status == RC_STATUS_OK;
    }

    if (!isMade)
    {
        LogError("rclone: operations/mkdir failed: %.*s", (int)reply.size, (char*)reply.data);
    }

    mmStackRewind(scratch, mark);
    return isMade;
}

// NOTE: An error stays on stack. A reply that isn't 200, or a finished job that didn't succeed, finishes the job with
// an error.
static void rcTakeCopyReply(MemoryStack* stack, i32 status, Str8 reply, RcloneCopyJob* job)
{
    MemoryStackMark stackMark = mmStackGetMark(stack);
    RcloneListJob parsed =
    {
        .id = job->id,
    };
    b32 isSuccessful = 0;
    b32 isParsed = rcParseJobReply(stack, reply, &parsed, &isSuccessful);

    job->id = parsed.id;
    if (status == RC_STATUS_OK && isParsed && !(parsed.isFinished && !isSuccessful))
    {
        job->isFinished = parsed.isFinished;
    }
    else
    {
        job->isFinished = 1;
        job->error = parsed.error;
        if (!isParsed)
        {
            mmStackRewind(stack, stackMark);
            job->error = Str32Lit("rclone: can't read its reply");
        }
        else if (!job->error.size)
        {
            job->error = Str32Lit("rclone: the copy failed with no error message");
        }
    }
}

static void rcCopyFileStart(MemoryStack* scratch, MemoryStack* stack, const char* const* parts, const Str32* values,
    u32 valueCount, RcloneCopyJob* job)
{
    MemoryStackMark mark = mmStackGetMark(scratch);

    RcloneCopyJob none = {0};
    *job = none;
    char* input = rcBuildInput(scratch, parts, values, valueCount);
    if (!input)
    {
        job->isFinished = 1;
        job->error = Str32Lit("rclone: out of memory");
        mmStackRewind(scratch, mark);
        return;
    }

    Str8 reply = {0};
    i32 status = rcCall(scratch, "operations/copyfile", input, &reply);
    rcTakeCopyReply(stack, status, reply, job);
    mmStackRewind(scratch, mark);
}

void rcDownloadStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remotePath, Str32 localPath,
    RcloneExisting existing, RcloneCopyJob* job)
{
    const char* const parts[] =
    {
        "{\"srcFs\": " RC_S3_FS_START,
        RC_S3_FS_REGION,
        RC_S3_FS_ACCESS_KEY_ID,
        RC_S3_FS_SECRET_ACCESS_KEY,
        "\"}, \"srcRemote\": \"",
        "\", \"dstFs\": " RC_LOCAL_FS_START,
        "\", \"dstRemote\": \"",
        RC_COPY_ENDS[existing],
    };
    Str32 localFolder = {0};

    Str32 localName = {0};
    rcSplitLocalPath(localPath, &localFolder, &localName);
    Str32 values[] = {s3->endpoint, s3->region, s3->accessKeyId, s3->secretAccessKey, remotePath, localFolder, localName};
    rcCopyFileStart(scratch, stack, parts, values, ArrayCount(values), job);
}

void rcUploadStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 localPath, Str32 remotePath,
    RcloneExisting existing, RcloneCopyJob* job)
{
    const char* const parts[] =
    {
        "{\"srcFs\": " RC_LOCAL_FS_START,
        "\", \"srcRemote\": \"",
        "\", \"dstFs\": " RC_S3_FS_START,
        RC_S3_FS_REGION,
        RC_S3_FS_ACCESS_KEY_ID,
        RC_S3_FS_SECRET_ACCESS_KEY,
        "\"}, \"dstRemote\": \"",
        RC_COPY_ENDS[existing],
    };
    Str32 localFolder = {0};
    Str32 localName = {0};
    rcSplitLocalPath(localPath, &localFolder, &localName);
    Str32 values[] = {localFolder, localName, s3->endpoint, s3->region, s3->accessKeyId, s3->secretAccessKey, remotePath};
    rcCopyFileStart(scratch, stack, parts, values, ArrayCount(values), job);
}

void rcCopyPoll(MemoryStack* scratch, MemoryStack* stack, RcloneCopyJob* job)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    char input[64];
    stbsp_snprintf(input, sizeof(input), "{\"jobid\": %lld}", (long long)job->id);
    Str8 reply = {0};
    i32 status = rcCall(scratch, "job/status", input, &reply);
    rcTakeCopyReply(stack, status, reply, job);

    // NOTE: An rc job counts its bytes in its own stats group, "job/<id>". rclone keeps a group until it is deleted.
    stbsp_snprintf(input, sizeof(input), "{\"group\": \"job/%lld\"}", (long long)job->id);
    if (job->isFinished)
    {
        rcCall(scratch, "core/stats-delete", input, &reply);
        mmStackRewind(scratch, mark);
        return;
    }

    status = rcCall(scratch, "core/stats", input, &reply);
    if (status == RC_STATUS_OK)
    {
        JsonReader json =
        {
            .at = reply.data,
            .end = reply.data + reply.size,
        };
        Str8 key = {0};
        while (jsonNextMember(&json, &key))
        {
            if (jsonKeyIs(key, "bytes"))
            {
                i64 bytes = jsonReadInteger(&json);
                job->bytesDone = bytes > 0 ? (uptr)bytes : 0;
            }
            else if (jsonKeyIs(key, "speed"))
            {
                f64 bytesPerSecond = jsonReadNumber(&json);
                job->bytesPerSecond = bytesPerSecond > 0.0 ? (uptr)bytesPerSecond : 0;
            }
            else
            {
                jsonSkipValue(&json);
            }
        }
    }

    mmStackRewind(scratch, mark);
}

void rcJobStop(MemoryStack* scratch, i64 jobId)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    char input[64];
    stbsp_snprintf(input, sizeof(input), "{\"jobid\": %lld}", (long long)jobId);

    Str8 reply = {0};
    // NOTE: Fails only for a job that already finished and was forgotten; either way no result comes.
    rcCall(scratch, "job/stop", input, &reply);
    mmStackRewind(scratch, mark);
}

#undef MM_SCOPE_NAME
