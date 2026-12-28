#pragma once

// Deletes the files and folders selected in a FileIndex from S3, up to 32 at the same time. The selection is the work
// list: keep the index unchanged while it runs.
//
//     FileDelete fileDelete = {0};
//     b32 needsDirMarker = delNeedsDirMarker(&fileIndex);
//     delStart(&fileDelete, &fileIndex, scratch, &connection, dirMarkerPath);
//     b32 isFinished = delUpdate(&fileDelete, &fileIndex, scratch, &connection, sysGetSeconds()); // every update
//     if (isFinished && fileDelete.error.size) { show failedCount and error; }
//
// A folder is gone with its last object. So when everything in the open folder goes, its ".dir" is uploaded first, and
// nothing is deleted when that fails. An entry that fails doesn't stop the others.

#include "FileIndex.h"
#include "RemoteFileSource.h"

#define DELETE_MAX_JOB_COUNT 32
#define DELETE_MAX_ERROR_LENGTH 512

typedef struct FileDelete
{
    b32 isRunning;
    b32 isCanceling; // NOTE: Nothing starts any more. It still runs until the started jobs stopped.
    u32 selectedCount;
    u32 finishedCount; // NOTE: Deleted, failed or stopped.
    u32 failedCount;
    Str32 error; // NOTE: The first one, in errorText. With failedCount 0 the ".dir" failed: nothing was deleted.
    u32 errorText[DELETE_MAX_ERROR_LENGTH];
    b32 isUploadingDirMarker;
    RemoteCopyJob dirMarkerJob;
    RemoteDeleteJob jobs[DELETE_MAX_JOB_COUNT]; // NOTE: Zeroed is free.
    u32 nextEntryIndex; // NOTE: Where to look for the next selected entry.
    f64 lastPollSeconds;
} FileDelete;

// Everything in the open folder is selected and nothing else would keep it: it has no ".dir" and isn't a bucket.
b32 delNeedsDirMarker(FileIndex* index);
// dirMarkerPath is a zero-byte local file, only used when delNeedsDirMarker; empty when it couldn't be written.
void delStart(FileDelete* fileDelete, FileIndex* index, Scratch scratch, const RemoteConnection* connection, Str32 dirMarkerPath);
// nowSeconds is from sysGetSeconds. Returns 1 once, when everything finished.
b32 delUpdate(FileDelete* fileDelete, FileIndex* index, Scratch scratch, const RemoteConnection* connection, f64 nowSeconds);
// Stops the running jobs. What is deleted already stays deleted.
void delCancel(FileDelete* fileDelete, MemoryStack* scratch);
