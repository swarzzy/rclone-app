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
    Str32 path; // NOTE: From the fs root, as rclone reports it.
    Str32 name;
    b32 isDir;
    i64 size; // NOTE: Bytes, as rclone reports them.
    i64 modifiedTime; // NOTE: Unix time, seconds; for S3, the object's LastModified.
} RcloneFile;

// NOTE: An S3 remote's settings. Empty keys list anonymously.
typedef struct RcloneS3Remote
{
    Str32 endpoint;
    Str32 region;
    Str32 accessKeyId;
    Str32 secretAccessKey;
} RcloneS3Remote;

// NOTE: An operations/list run as an rclone background job (rc "_async"), polled with job/status. Zeroed is not started.
typedef struct RcloneListJob
{
    i64 id;
    b32 finished;
    Str32 error; // NOTE: When it failed: rclone's error text.
    RcloneFile* files; // NOTE: Directories first, preserving rclone order within each group.
    u32 fileCount;
} RcloneListJob;

// Lists one level of s3 at remote, "bucket/path" (empty lists the buckets). A failed start finishes the job with an
// error on stack. The reply goes on scratch, which is rewound.
void rcListStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remote, RcloneListJob* job);
// Asks rclone how the job is doing, while !job->finished. Once it finished, its files or error are pushed on stack.
// rclone forgets a finished job after a minute, so poll more often than that.
void rcListPoll(MemoryStack* scratch, MemoryStack* stack, RcloneListJob* job);
// NOTE: An operations/copyfile run as an rclone background job (rc "_async"), polled with job/status and core/stats.
// Zeroed is not started.
typedef struct RcloneCopyJob
{
    i64 id;
    b32 finished;
    Str32 error; // NOTE: When it failed: rclone's error text.
    uptr bytesDone; // NOTE: Copied so far, while it runs. A retry inside rclone counts its bytes again.
    uptr bytesPerSecond; // NOTE: rclone's average, updated once a second.
} RcloneCopyJob;

// Copies one file from s3 "bucket/path" to localPath, an absolute path, replacing a file there; rclone makes missing
// folders. A failed start finishes the job with an error on stack. The reply goes on scratch, which is rewound.
void rcDownloadStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remotePath, Str32 localPath, RcloneCopyJob* job);
// The other way: localPath to s3 "bucket/path", replacing an object there.
void rcUploadStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 localPath, Str32 remotePath, RcloneCopyJob* job);
// Asks rclone how the job is doing, while !job->finished; an error goes on stack. Poll more often than once a minute.
void rcCopyPoll(MemoryStack* scratch, MemoryStack* stack, RcloneCopyJob* job);
// Asks a running job to stop and returns at once. A copy then finishes with an error, or without one if it was done
// already: keep polling it.
void rcJobStop(MemoryStack* scratch, i64 jobId);
