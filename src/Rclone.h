#pragma once

// rclone, through librclone.dll (built from librclone/, see BuildRclone.cs there). Every call is an rc call
// (https://rclone.org/rc/): a method name and a JSON object in, an HTTP status and a JSON object out.

#include "Base.h"
#include "Memory.h"

// librclone.dll's exports (librclone/librclone.go). The platform layer loads the DLL and never unloads it: the Go
// runtime can't unload.
typedef struct RcloneRpcResult
{
    char* output;
    int status;
} RcloneRpcResult;

typedef void RcloneInitializeProc(void);
typedef RcloneRpcResult RcloneRpcProc(char* method, char* input);
typedef void RcloneFreeStringProc(char* str);

typedef struct RcloneLibrary
{
    RcloneInitializeProc* initialize;
    RcloneRpcProc* rpc;
    RcloneFreeStringProc* freeString;
} RcloneLibrary;

// Starts rclone with the app's own config, exeDirectory/rclone.conf (never the user's rclone.conf), and its log
// in exeDirectory/rclone.log. exeDirectory ends in a separator. Logs why and returns 0 when it can't.
// Call once, before any rcCall.
// NOTE: rclone points the process's stderr at its log file.
b32 rcInit(MemoryStack* scratch, const RcloneLibrary* library, Str8 exeDirectory);
// input is a JSON object, or "" for none. Returns the status, 200 on success; output is the reply, pushed on stack
// with no terminator (empty when the stack is full). When rclone didn't start: status 0 and an rc-style error reply.
i32 rcCall(MemoryStack* stack, const char* method, const char* input, Str8* output);

typedef struct RcloneFile
{
    Str8 path; // NOTE: UTF-8, from the listed root: under "s3:" it starts with the bucket.
    i64 size; // NOTE: Bytes, as rclone reports them.
} RcloneFile;

// NOTE: An operations/list run as an rclone background job (rc "_async"), polled with job/status. Zeroed is not started.
typedef struct RcloneListJob
{
    i64 id;
    b32 finished;
    Str8 error; // NOTE: When it failed: rclone's error text.
    RcloneFile* files;
    u32 fileCount;
} RcloneListJob;

// Starts listing every file under fs ("s3:" walks every bucket; a local path works too), with sizes but no mod times:
// on S3 each mod time costs a request. A start that fails finishes the job with the error. The reply goes on scratch,
// which is rewound; the error on stack.
void rcListStart(MemoryStack* scratch, MemoryStack* stack, Str8 fs, RcloneListJob* job);
// Asks rclone how the job is doing, while !job->finished. Once it finished, its files or error are pushed on stack.
// rclone forgets a finished job after a minute, so poll more often than that.
void rcListPoll(MemoryStack* scratch, MemoryStack* stack, RcloneListJob* job);
