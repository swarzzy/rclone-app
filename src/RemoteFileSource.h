#pragma once

// Remote file source: lists a remote directory without blocking. The caller starts a listing and polls it every update
// on the main thread; one listing runs at a time.
//
//     remoteCreate(&remote, listingStack);  // dedicated stack supplied by the caller
//     remoteStartListDir(&remote, Str32Lit("bucket/sub"));  // replaces a listing still running
//     RemoteListDirResult result = remotePollListDir(&remote);
//     if (result.isFinished && !result.hasFailed) { use result.listing; }
//
// TODO: Mocked: a fixed fake tree (fake-bucket with sub, sub/deep, many: 300 files, huge: 10050 files), each listing
// REMOTE_FAKE_DELAY_SECONDS after its start. A directory not in the tree lists empty, as an S3 prefix with no keys does.

#include "Base.h"
#include "Memory.h"

#define REMOTE_FAKE_DELAY_SECONDS 0.3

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
} RemoteListing;

typedef struct RemoteFileSource
{
    const char* configFileName; // NOTE: Next to the exe. Tests and UI scripts use their own.
    MemoryStack stack; // NOTE: The running listing's path and its result, rewound by every start.
    Str32 dirPath; // NOTE: The last listing's path, on the stack.
    f64 listingReadySeconds;
    b32 isListing;
    b32 hasFailed; // NOTE: The path didn't fit the stack: the poll that finishes the listing fails it.
} RemoteFileSource;

typedef struct RemoteListDirResult
{
    b32 isFinished; // NOTE: 1 once, on the poll that finishes the listing.
    b32 hasFailed; // NOTE: The listing didn't fit the source's memory.
    RemoteListing listing; // NOTE: Valid until the next remoteStartListDir.
} RemoteListDirResult;

// Takes a dedicated stack and rewinds it for each listing.
void remoteCreate(RemoteFileSource* remote, MemoryStack stack);
// Copies dirPath. Fails the listing (hasFailed on the next poll) when the path doesn't fit.
void remoteStartListDir(RemoteFileSource* remote, Str32 dirPath);
// The running listing never finishes; nothing when none runs.
void remoteCancelListDir(RemoteFileSource* remote);
RemoteListDirResult remotePollListDir(RemoteFileSource* remote);
