#pragma once

// Folder transfer: reads a whole folder with rclone. A download queues one transfer per file in TransferDb and makes every
// folder, so empty ones arrive too. An upload queues nothing: it gives the files S3 doesn't have as they are, so the user
// can be asked about the changed ones first. A failed or canceled read gives and queues nothing.
//
//     FolderTransfer folder = {.direction = ..., .remotePath = Str32Lit("bucket/photos"), ...};
//     FolderTransferResult result = folderUpdate(&folder, &db, scratch, remotes, remoteCount, sysGetSeconds()); // every update
//     if (result.isFinished) { show result.error; uploads: queue result.files; }
//     folderCancel(&folder, scratch.first);                       // instead, to stop

#include "TransferManager.h"

// The texts belong to the caller and stay valid until it finished. Zeroed after the texts is not started.
typedef struct FolderTransfer
{
    TransferDirection direction;
    RcloneExisting existing; // NOTE: Downloads: for each file.
    Str32 remoteName;
    Str32 remotePath; // NOTE: Both folders themselves, "bucket/photos" and "C:\\photos", with no separator at the end.
    Str32 localPath;
    i64 jobId; // NOTE: The running comparison or listing. 0 before it starts.
    i64 comparisonId; // NOTE: Uploads: the finished comparison, while the local folder is listed.
    f64 lastPollTime; // NOTE: Seconds.
} FolderTransfer;

typedef struct FolderTransferResult
{
    b32 isFinished; // NOTE: Once.
    Str32 error; // NOTE: When reading it failed: rclone's error, on scratch.second.
    // NOTE: Uploads, on scratch.second. path is from the folder. match is LocalOnly or Differs. A folder is there when S3
    // has no ".dir" for it.
    RcloneFile* files;
    u32 fileCount;
    b32 isDirMarkerMissing; // NOTE: Uploads: S3 has no ".dir" for the folder itself.
    u32 queuedCount; // NOTE: Downloads.
    u32 badNameCount; // NOTE: Left out: a name with a "\", or a path part "." or "..".
    u32 failedCount; // NOTE: Downloads that couldn't be queued and folders that couldn't be made.
} FolderTransferResult;

// now is from sysGetSeconds.
FolderTransferResult folderUpdate(FolderTransfer* folder, TransferDb* db, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, f64 now);
void folderCancel(FolderTransfer* folder, MemoryStack* scratch);
// folder, separator, path (its "/" replaced by separator) and suffix, on stack. Size 0 when stack is full.
Str32 folderJoinPath(MemoryStack* stack, Str32 folder, u32 separator, Str32 path, Str32 suffix);
