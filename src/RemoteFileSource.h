#pragma once

// Remote file source. Start a listing and poll it every update on the main thread. One listing runs at a time.
//
//     remoteCreate(&remote, listingStack);  // dedicated stack supplied by the caller
//     remoteStartListDir(&remote, Str32Lit("bucket/sub"));  // replaces a listing still running
//     RemoteListDirResult result = remotePollListDir(&remote);
//     if (result.isFinished && !result.hasFailed) { use result.listing; }
//
// Mocked for now. Each start reads remote.conf next to the exe (root path, then optional delay in seconds, default
// 0.3). The first poll after the delay lists the directory under that root. A .virtual_dir file in the root supplies
// the whole tree instead, in README.md's fixture format, with one fixed modified time. The empty path lists the root.
// A new start replaces a pending listing and invalidates the previous result. Cancellation produces no result.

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
    struct RemoteConfig* config; // NOTE: Null when starting the listing failed.
    MemoryStack stack; // NOTE: Path, config and result, rewound by every start.
    Str32 dirPath; // NOTE: The last listing's path, on the stack.
    f64 listingReadySeconds;
    b32 isListing;
} RemoteFileSource;

typedef struct RemoteListDirResult
{
    b32 isFinished; // NOTE: 1 once, on the poll that finishes the listing.
    b32 hasFailed; // NOTE: Config, directory, fixture or memory error. The listing is empty.
    RemoteListing listing; // NOTE: Valid until the next remoteStartListDir.
} RemoteListDirResult;

// Takes a dedicated stack and rewinds it for each listing.
void remoteCreate(RemoteFileSource* remote, MemoryStack stack);
// Copies dirPath, which can point into the previous listing.
void remoteStartListDir(RemoteFileSource* remote, Str32 dirPath);
void remoteCancelListDir(RemoteFileSource* remote);
RemoteListDirResult remotePollListDir(RemoteFileSource* remote);
