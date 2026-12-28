#define MM_SCOPE_NAME "FolderTransfer"

#include "FolderTransfer.h"
#include "Strings.h"
#include "Utf8.h"

Str32 folderJoinPath(MemoryStack* stack, Str32 folder, u32 separator, Str32 path, Str32 suffix)
{
    Str32 result = {0};
    uptr length = folder.size + 1 + path.size + suffix.size;
    result.data = mmStackPushAligned(stack, length * sizeof(u32), _Alignof(u32));
    if (!result.data)
    {
        return result;
    }

    for (uptr i = 0; i < folder.size; i += 1)
    {
        result.data[result.size++] = folder.data[i];
    }

    result.data[result.size++] = separator;

    for (uptr i = 0; i < path.size; i += 1)
    {
        result.data[result.size++] = path.data[i] == '/' ? separator : path.data[i];
    }

    for (uptr i = 0; i < suffix.size; i += 1)
    {
        result.data[result.size++] = suffix.data[i];
    }

    return result;
}

static void folderQueueDownloads(const FolderTransfer* folder, TransferDb* db, MemoryStack* scratch, FolderTransferResult* result)
{
    b32 isTargetMade = remoteMakeLocalFolder(scratch, folder->localPath, Str32Lit(""));
    if (!isTargetMade)
    {
        result->failedCount += 1;
        return;
    }

    for (u32 i = 0; i < folder->job.fileCount; i += 1)
    {
        const RemoteTreeFile* file = &folder->job.files[i];
        MemoryStackMark mark = mmStackGetMark(scratch);
        Str32 remotePath = folderJoinPath(scratch, folder->remotePath, '/', file->path, Str32Lit(""));
        Str32 localPath = folderJoinPath(scratch, folder->localPath, '\\', file->path, Str32Lit(""));
        b32 isAllowed = xferIsDownloadAllowed(remotePath, localPath);

        if (!file->isDir)
        {
            // NOTE: Also one that isn't allowed: it goes to the failed ones when its turn comes.
            RemoteVersion noVersion = {0};
            b32 isQueued = tdbAppendPending(db, scratch, folder->direction, folder->existing, noVersion, folder->remoteName,
                remotePath, localPath, file->size, 0);
            result->queuedCount += isQueued != 0;
            result->failedCount += !isQueued;
        }
        else if (isAllowed)
        {
            b32 isFolderMade = remoteMakeLocalFolder(scratch, folder->localPath, file->path);
            result->failedCount += !isFolderMade;
        }
        else
        {
            Str8 remotePathUtf8 = utf8FromStr32(scratch, remotePath);
            LogError("Windows doesn't allow this folder name: %.*s", (int)remotePathUtf8.size, (char*)remotePathUtf8.data);
        }

        mmStackRewind(scratch, mark);
    }
}

// NOTE: Moves the files to upload, and the folders that need a ".dir", to the front of the job's.
static void folderKeepUploads(const FolderTransfer* folder, FolderTransferResult* result)
{
    result->needsDirMarker = folder->job.needsDirMarker;
    result->files = folder->job.files;
    for (u32 i = 0; i < folder->job.fileCount; i += 1)
    {
        RemoteTreeFile file = folder->job.files[i];
        if (!file.isDir || file.needsDirMarker)
        {
            result->files[result->fileCount] = file;
            result->fileCount += 1;
        }
    }
}

static void folderStart(FolderTransfer* folder, Scratch scratch, const TransferRemote* remotes, u32 remoteCount)
{
    RemoteTreeJob* job = &folder->job;
    b32 isUpload = folder->direction == TransferDirection_Upload;
    b32 isAllowed = isUpload || xferIsDownloadAllowed(folder->remotePath, folder->localPath);
    const RemoteConnection* connection = xferFindConnection(remotes, remoteCount, folder->remoteName);

    if (!isAllowed)
    {
        job->isFinished = 1;
        job->error = Str32Lit("Windows doesn't allow this folder name");
    }
    else if (!connection)
    {
        job->isFinished = 1;
        job->error = Str32Lit("its remote was removed or renamed");
    }
    else if (isUpload)
    {
        remoteStartCompareTree(scratch, connection, folder->localPath, folder->remotePath, job);
    }
    else
    {
        remoteStartListTree(scratch, connection, folder->remotePath, job);
    }
}

FolderTransferResult folderUpdate(FolderTransfer* folder, TransferDb* db, Scratch scratch, const TransferRemote* remotes,
    u32 remoteCount, f64 nowSeconds)
{
    FolderTransferResult result = {0};
    if (folder->job.id && nowSeconds - folder->lastPollSeconds < XFER_POLL_INTERVAL_SECONDS)
    {
        return result;
    }

    folder->lastPollSeconds = nowSeconds;

    if (folder->job.id)
    {
        remotePollTree(scratch, &folder->job);
    }
    else
    {
        folderStart(folder, scratch, remotes, remoteCount);
    }

    if (!folder->job.isFinished)
    {
        return result;
    }

    result.isFinished = 1;
    result.error = folder->job.error;
    if (!result.error.size && folder->direction == TransferDirection_Upload)
    {
        folderKeepUploads(folder, &result);
    }
    else if (!result.error.size)
    {
        folderQueueDownloads(folder, db, scratch.first, &result);
    }

    RemoteTreeJob notStarted = {0};
    folder->job = notStarted;
    return result;
}

void folderCancel(FolderTransfer* folder, MemoryStack* scratch)
{
    remoteCancelTree(scratch, &folder->job);
}

#undef MM_SCOPE_NAME
