#pragma once

// Remote file source: lists an S3 remote. Start a listing and poll it every update on the main thread. One listing runs
// at a time.
//
//     remoteCreate(&remote, listingStack, &frameStack);
//     remoteSetConnection(&remote, &connection);           // copied; stops a running listing
//     remoteStartListDir(&remote, Str32Lit("bucket/sub"));  // stops a listing still running
//     RemoteListDirResult result = remotePollListDir(&remote);
//     if (result.isFinished && !result.error.size) { use result.listing; }
//
// A path starts with the bucket; the empty path lists the buckets. Listings hide ".dir", the zero-byte object every
// folder holds so it stays when empty. A new start or a cancel stops the running listing, and its result never comes.
// This is the app's only view of the backend: rclone lives in RemoteFileSource.c and Rclone.c.

#include "Base.h"
#include "Memory.h"

// NOTE: Empty keys list anonymously.
typedef struct RemoteConnection
{
    Str32 endpoint;
    Str32 region;
    Str32 accessKeyId;
    Str32 secret;
} RemoteConnection;

typedef struct RemoteFile
{
    Str32 key; // NOTE: Full path, starting with the directory's path.
    uptr size; // NOTE: Bytes.
    i64 modifiedTime; // NOTE: Unix time, seconds.
} RemoteFile;

typedef struct RemoteListing
{
    Str32* childDirNames; // NOTE: Full paths of the subdirectories.
    u32 childDirCount;
    RemoteFile* files;
    u32 fileCount;
    b32 hasDirMarker; // NOTE: The directory holds its hidden ".dir".
} RemoteListing;

typedef struct RemoteFileSource
{
    MemoryStack stack;
    MemoryStack* scratch;
    MemoryStackMark connectionStart;
    MemoryStackMark listingStart; // NOTE: After the connection; each start reuses the space from here.
    RemoteConnection connection; // NOTE: On the stack.
    i64 jobId;
    b32 isListing;
    Str32 startError; // NOTE: A start that failed at once: the first poll reports it.
} RemoteFileSource;

typedef struct RemoteListDirResult
{
    b32 isFinished; // NOTE: 1 once, on the poll that finishes the listing.
    Str32 error; // NOTE: When it failed: the backend's error text. The listing is empty.
    RemoteListing listing; // NOTE: Valid until the next remoteStartListDir.
} RemoteListDirResult;

// The caller supplies a dedicated stack for the listings and a scratch stack that outlives the source.
void remoteCreate(RemoteFileSource* remote, MemoryStack stack, MemoryStack* scratch);
void remoteSetConnection(RemoteFileSource* remote, const RemoteConnection* connection);
// Copies dirPath, which can point into the previous listing.
void remoteStartListDir(RemoteFileSource* remote, Str32 dirPath);
void remoteCancelListDir(RemoteFileSource* remote);
RemoteListDirResult remotePollListDir(RemoteFileSource* remote);
