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

// What rcCompareStart found out about a file.
typedef enum RcloneMatch
{
    RcloneMatch_Unknown, // NOTE: Not compared.
    RcloneMatch_Same,
    RcloneMatch_Differs, // NOTE: Or one of them couldn't be read.
    RcloneMatch_LocalOnly,
    RcloneMatch_RemoteOnly
} RcloneMatch;

typedef struct RcloneFile
{
    Str32 path; // NOTE: From the fs root, as rclone reports it.
    Str32 name;
    b32 isDir;
    i64 size; // NOTE: Bytes, as rclone reports them.
    i64 modifiedTime; // NOTE: Unix time, seconds; for S3, the object's LastModified.
    RcloneMatch match;
    // NOTE: From rcStatStart only.
    i64 uploadTime; // NOTE: Unix time, seconds: the object's LastModified. 0 when rclone gave none.
    i64 storedModifiedTime; // NOTE: Unix time in 100 ns: the local file's, which rclone stores with an upload. 0 when there is none.
} RcloneFile;

// NOTE: An S3 remote's settings. Empty keys list anonymously.
typedef struct RcloneS3Remote
{
    Str32 endpoint;
    Str32 region;
    Str32 accessKeyId;
    Str32 secretAccessKey;
} RcloneS3Remote;

// NOTE: An operations/list, operations/stat or operations/check run as an rclone background job (rc "_async"), polled with job/status. Zeroed is not started.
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
// Lists everything below s3 "bucket/path", or below the local folder at localPath, an absolute path: all levels, with no
// modified times. The files' paths start with remote, or with the local folder's name.
void rcListRemoteTreeStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remote, RcloneListJob* job);
void rcListLocalTreeStart(MemoryStack* scratch, MemoryStack* stack, Str32 localPath, RcloneListJob* job);
// Reads one object, s3 "bucket/path": job's only file, or none when it isn't there.
void rcStatStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remote, RcloneListJob* job);
// Compares the files below the local folder at localPath with those below s3 "bucket/path", by size and MD5. job's files
// then have only a path, from the two folders, and a match, in no order. An object without an MD5 (uploaded in parts by
// another program) counts as the same when its size is.
void rcCompareStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 localPath, Str32 remote, RcloneListJob* job);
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

// What a copy does when its target exists already.
typedef enum RcloneExisting
{
    RcloneExisting_Overwrite, // NOTE: Always copies, also over a file of the same size and time.
    RcloneExisting_Skip, // NOTE: Keeps it and succeeds.
    RcloneExisting_Fail, // NOTE: Only when its size or modified time differs.
    RcloneExisting_Count
} RcloneExisting;

// Copies one file from s3 "bucket/path" to localPath, an absolute path; rclone makes missing folders, and writes
// characters Windows doesn't allow in names as similar ones. A failed start finishes the job with an error on
// stack. The reply goes on scratch, which is rewound.
void rcDownloadStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 remotePath, Str32 localPath,
    RcloneExisting existing, RcloneCopyJob* job);
// The other way: localPath to s3 "bucket/path".
void rcUploadStart(MemoryStack* scratch, MemoryStack* stack, const RcloneS3Remote* s3, Str32 localPath, Str32 remotePath,
    RcloneExisting existing, RcloneCopyJob* job);
// Makes the folder path, "a/b", below the local folder root, and every missing one above it. Logs why and returns 0 when
// it can't. scratch is rewound.
b32 rcMakeLocalFolder(MemoryStack* scratch, Str32 root, Str32 path);
// Asks rclone how the job is doing, while !job->finished; an error goes on stack. Poll more often than once a minute.
void rcCopyPoll(MemoryStack* scratch, MemoryStack* stack, RcloneCopyJob* job);
// Asks a running job to stop and returns at once. A copy then finishes with an error, or without one if it was done
// already: keep polling it.
void rcJobStop(MemoryStack* scratch, i64 jobId);
