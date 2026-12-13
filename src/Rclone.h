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
} RcloneFile;

// NOTE: An operations/list run as an rclone background job (rc "_async"), polled with job/status. Zeroed is not started.
typedef struct RcloneListJob
{
    i64 id;
    b32 finished;
    Str32 error; // NOTE: When it failed: rclone's error text.
    RcloneFile* files; // NOTE: Directories first, preserving rclone order within each group.
    u32 fileCount;
} RcloneListJob;

// Lists one level at remote, a path from the fs root (empty lists the root; for "s3:" that means buckets).
// Skips mod times, which cost a request per S3 object. A failed start finishes the job with an error on stack.
// The reply goes on scratch, which is rewound.
void rcListStart(MemoryStack* scratch, MemoryStack* stack, Str8 fs, Str32 remote, RcloneListJob* job);
// Asks rclone how the job is doing, while !job->finished. Once it finished, its files or error are pushed on stack.
// rclone forgets a finished job after a minute, so poll more often than that.
void rcListPoll(MemoryStack* scratch, MemoryStack* stack, RcloneListJob* job);
// Asks rclone to stop the job; its reply is ignored. The reply goes on scratch, which is rewound.
void rcJobStop(MemoryStack* scratch, i64 id);

// NOTE: Zeroed is by name, ascending.
typedef enum RcloneSort
{
    RcloneSort_NameAscending,
    RcloneSort_NameDescending,
    RcloneSort_SizeAscending,
    RcloneSort_SizeDescending,
    RcloneSort_Count
} RcloneSort;

// Sorts a listing with directories first, as rcListPoll gives it. Directories stay first and go by name (descending
// only for RcloneSort_NameDescending: they have no size). Names compare ignoring ASCII case, then by code point; equal
// sizes go by name.
void rcSortFiles(RcloneFile* files, u32 count, RcloneSort sort);
