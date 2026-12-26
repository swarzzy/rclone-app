#pragma once

// Folder transfer: lists a whole folder with rclone, then queues one transfer per file in TransferDb. Nothing is queued
// before the listing is complete. Uploads add a ".dir" to every folder, downloads leave them out and make every folder,
// so empty ones arrive too.
//
//     FolderTransfer folder = {.direction = ..., .remotePath = Str32Lit("bucket/photos"), ...};
//     FolderTransferResult result = folderUpdate(&folder, &db, scratch, remotes, remoteCount, sysGetSeconds()); // every update
//     if (result.isFinished) { show result.error; }
//     folderCancel(&folder, scratch.first);                       // instead, to stop: queues nothing

#include "TransferManager.h"

// The texts belong to the caller and stay valid until it finished. Zeroed after the texts is not started.
typedef struct FolderTransfer
{
    TransferDirection direction;
    RcloneExisting existing; // NOTE: For each file. A ".dir" that exists is kept.
    Str32 remoteName;
    Str32 remotePath; // NOTE: Both folders themselves, "bucket/photos" and "C:\\photos", with no separator at the end.
    Str32 localPath;
    Str32 dirMarkerPath; // NOTE: Uploads: the zero-byte local file sent as every ".dir".
    i64 jobId; // NOTE: The listing. 0 before it starts.
    f64 lastPollTime; // NOTE: Seconds.
} FolderTransfer;

typedef struct FolderTransferResult
{
    b32 isFinished; // NOTE: Once.
    Str32 error; // NOTE: When the listing failed: rclone's error, on scratch.second. Nothing was queued.
    u32 queuedCount;
    u32 badNameCount; // NOTE: Left out: a name with a "\", or a path part "." or "..".
    u32 failedCount; // NOTE: Transfers that couldn't be queued and folders that couldn't be made.
} FolderTransferResult;

// now is from sysGetSeconds.
FolderTransferResult folderUpdate(FolderTransfer* folder, TransferDb* db, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, f64 now);
void folderCancel(FolderTransfer* folder, MemoryStack* scratch);
