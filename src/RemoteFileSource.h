#pragma once

// Remote file source: lists a remote directory without blocking. The caller starts a listing and polls it every update
// on the main thread; one listing runs at a time.
//
//     remoteStartListDir(&remote, Str32Lit("bucket/sub"), sysGetSeconds());  // replaces a listing still running
//     RemoteListDirResult result = remotePollListDir(&remote, sysGetSeconds());
//     if (result.isFinished && !result.hasFailed) { use result.listing; }
//
// TODO: Mocked: a fixed fake tree (fake-bucket with sub, sub/deep, many: 300 files, huge: 10050 files), each listing
// REMOTE_FAKE_DELAY_SECONDS after its start. A directory not in the tree lists empty, as an S3 prefix with no keys does.

#include "Base.h"
#include "Memory.h"
#include "FileCache.h"

#define REMOTE_FAKE_DELAY_SECONDS 0.3

typedef struct RemoteFileSource
{
    MemoryStack stack; // NOTE: The running listing's path and its result, rewound by every start.
    Str32 dirPath;
    f64 startSeconds;
    b32 isListing;
    b32 hasFailed; // NOTE: The path didn't fit the stack: the poll that finishes the listing fails it.
} RemoteFileSource;

typedef struct RemoteListDirResult
{
    b32 isFinished; // NOTE: 1 once, on the poll that finishes the listing.
    b32 hasFailed; // NOTE: The listing didn't fit the source's memory.
    FileCacheListing listing; // NOTE: Full paths, as FileCache keeps them; valid until the next remoteStartListDir.
} RemoteListDirResult;

// Returns 0 when the address space can't be reserved.
b32 remoteCreate(RemoteFileSource* remote);
// Copies dirPath. Fails the listing (hasFailed on the next poll) when the path doesn't fit.
void remoteStartListDir(RemoteFileSource* remote, Str32 dirPath, f64 nowSeconds);
// The running listing never finishes; nothing when none runs.
void remoteCancelListDir(RemoteFileSource* remote);
RemoteListDirResult remotePollListDir(RemoteFileSource* remote, f64 nowSeconds);
