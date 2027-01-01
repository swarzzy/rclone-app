#define MM_SCOPE_NAME "FileDelete"

#include "FileDelete.h"
#include "Strings.h"

#include <string.h>

#define DELETE_POLL_INTERVAL_SECONDS 0.05

b32 delNeedsDirMarker(FileIndex* index)
{
    // NOTE: "bucket" has no path above it.
    Str32 parentPath = str32GetParentPath(index->dirPath);
    b32 isListCut = index->entryCount < index->dirEntryCount;
    if (!parentPath.size || isListCut || index->hasDirMarker)
    {
        return 0;
    }

    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        if (!index->entries[i].isSelected)
        {
            return 0;
        }
    }
    return 1;
}

// NOTE: Keeps the first error, cut to DELETE_MAX_ERROR_LENGTH.
static void delKeepError(FileDelete* fileDelete, Str32 error)
{
    if (fileDelete->error.size)
    {
        return;
    }

    fileDelete->error.data = fileDelete->errorText;
    fileDelete->error.size = error.size < DELETE_MAX_ERROR_LENGTH ? error.size : DELETE_MAX_ERROR_LENGTH;
    memcpy(fileDelete->errorText, error.data, fileDelete->error.size * sizeof(u32));
}

void delStart(FileDelete* fileDelete, FileIndex* index, Scratch scratch, const RemoteConnection* connection, Str32 dirMarkerPath)
{
    memset(fileDelete, 0, sizeof(*fileDelete));
    fileDelete->isRunning = 1;
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        fileDelete->selectedCount += index->entries[i].isSelected != 0;
    }

    fileDelete->isUploadingDirMarker = delNeedsDirMarker(index);
    if (!fileDelete->isUploadingDirMarker)
    {
        return;
    }

    if (dirMarkerPath.size)
    {
        MemoryStackMark mark = mmStackGetMark(scratch.second);
        Str32 remotePath = str32Concat(scratch.second, index->dirPath, Str32Lit("/.dir"));
        remoteStartUpload(scratch, connection, dirMarkerPath, remotePath, RemoteExisting_Skip, &fileDelete->dirMarkerJob);
        if (fileDelete->dirMarkerJob.error.size)
        {
            delKeepError(fileDelete, fileDelete->dirMarkerJob.error);
        }
        mmStackRewind(scratch.second, mark);
    }
    else
    {
        fileDelete->dirMarkerJob.isFinished = 1;
        delKeepError(fileDelete, Str32Lit("Couldn't write the .dir file to upload."));
    }
}

// NOTE: Returns 1 while the ".dir" is on its way.
static b32 delUpdateDirMarker(FileDelete* fileDelete, Scratch scratch)
{
    RemoteCopyJob* job = &fileDelete->dirMarkerJob;
    if (!job->isFinished)
    {
        remotePollCopy(scratch, job);
        if (job->error.size && !fileDelete->isCanceling)
        {
            delKeepError(fileDelete, job->error);
        }
    }

    fileDelete->isUploadingDirMarker = !job->isFinished;
    return fileDelete->isUploadingDirMarker;
}

// NOTE: Frees a finished job for the next entry. A stopped job's error isn't one.
static void delTakeJob(FileDelete* fileDelete, RemoteDeleteJob* job)
{
    if (!job->isFinished)
    {
        return;
    }

    fileDelete->finishedCount += 1;
    if (job->error.size && !fileDelete->isCanceling)
    {
        fileDelete->failedCount += 1;
        delKeepError(fileDelete, job->error);
    }

    RemoteDeleteJob notStarted = {0};
    *job = notStarted;
}

// NOTE: Starts the next selected entry, if any is left.
static void delStartNextEntry(FileDelete* fileDelete, FileIndex* index, Scratch scratch, const RemoteConnection* connection,
    RemoteDeleteJob* job)
{
    while (fileDelete->nextEntryIndex < index->entryCount && !index->entries[fileDelete->nextEntryIndex].isSelected)
    {
        fileDelete->nextEntryIndex += 1;
    }

    if (fileDelete->nextEntryIndex == index->entryCount)
    {
        return;
    }

    FileIndexEntry* entry = &index->entries[fileDelete->nextEntryIndex];
    fileDelete->nextEntryIndex += 1;

    Str32 path = fiGetEntryPath(index, entry);
    if (entry->isDir)
    {
        remoteStartDeleteFolder(scratch, connection, path, job);
    }
    else
    {
        remoteStartDeleteFile(scratch, connection, path, job);
    }
}

b32 delUpdate(FileDelete* fileDelete, FileIndex* index, Scratch scratch, const RemoteConnection* connection, f64 nowSeconds)
{
    if (!fileDelete->isRunning || nowSeconds - fileDelete->lastPollSeconds < DELETE_POLL_INTERVAL_SECONDS)
    {
        return 0;
    }
    fileDelete->lastPollSeconds = nowSeconds;

    if (fileDelete->isUploadingDirMarker)
    {
        b32 isStillUploading = delUpdateDirMarker(fileDelete, scratch);
        if (isStillUploading)
        {
            return 0;
        }
        if (fileDelete->error.size)
        {
            fileDelete->isRunning = 0;
            return 1;
        }
    }

    b32 isAnyJobRunning = 0;
    for (u32 i = 0; i < DELETE_MAX_JOB_COUNT; i += 1)
    {
        RemoteDeleteJob* job = &fileDelete->jobs[i];
        if (job->id)
        {
            remotePollDelete(scratch, job);
            delTakeJob(fileDelete, job);
        }

        if (!job->id && !fileDelete->isCanceling)
        {
            delStartNextEntry(fileDelete, index, scratch, connection, job);
            delTakeJob(fileDelete, job);
        }

        isAnyJobRunning |= job->id != 0;
    }

    // NOTE: Starts that all fail leave entries for the next update.
    b32 isAnyEntryLeft = !fileDelete->isCanceling && fileDelete->finishedCount < fileDelete->selectedCount;
    fileDelete->isRunning = isAnyJobRunning || isAnyEntryLeft;
    return !fileDelete->isRunning;
}

void delCancel(FileDelete* fileDelete, MemoryStack* scratch)
{
    fileDelete->isCanceling = 1;
    if (fileDelete->isUploadingDirMarker && fileDelete->dirMarkerJob.id)
    {
        remoteStopJob(scratch, fileDelete->dirMarkerJob.id);
    }

    for (u32 i = 0; i < DELETE_MAX_JOB_COUNT; i += 1)
    {
        if (fileDelete->jobs[i].id)
        {
            remoteStopJob(scratch, fileDelete->jobs[i].id);
        }
    }
}

#undef MM_SCOPE_NAME
