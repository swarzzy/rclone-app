#define MM_SCOPE_NAME "FolderTransfer"

#include "FolderTransfer.h"
#include "Strings.h"
#include "Utf8.h"

// NOTE: The local path of path (from the folder, "a/b") would mean another place: S3 allows any of these.
static b32 folderIsPathUsable(Str32 path)
{
    uptr partStart = 0;
    for (uptr i = 0; i <= path.size; i += 1)
    {
        if (i < path.size && path.data[i] == '\\')
        {
            return 0;
        }
        if (i == path.size || path.data[i] == '/')
        {
            Str32 part =
            {
                .data = path.data + partStart,
                .size = i - partStart,
            };
            b32 isSameFolder = str32Equals(part, Str32Lit("."));
            b32 isParentFolder = str32Equals(part, Str32Lit(".."));
            if (!part.size || isSameFolder || isParentFolder)
            {
                return 0;
            }
            partStart = i + 1;
        }
    }
    return 1;
}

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

static void folderCountQueued(FolderTransferResult* result, b32 isQueued)
{
    result->queuedCount += isQueued != 0;
    result->failedCount += !isQueued;
}

static void folderQueueFile(const FolderTransfer* folder, TransferDb* db, MemoryStack* scratch, Str32 path, uptr size, FolderTransferResult* result)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    Str32 remotePath = folderJoinPath(scratch, folder->remotePath, '/', path, Str32Lit(""));
    Str32 localPath = folderJoinPath(scratch, folder->localPath, '\\', path, Str32Lit(""));
    RemoteVersion noVersion = {0};
    b32 isQueued = tdbAppendPending(db, scratch, folder->direction, folder->existing, noVersion, folder->remoteName, remotePath, localPath, size, 0);
    folderCountQueued(result, isQueued);
    mmStackRewind(scratch, mark);
}

static void folderLeaveOut(Str32 path, MemoryStack* scratch, FolderTransferResult* result)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    Str8 pathUtf8 = utf8FromStr32(scratch, path);
    LogError("left out of the folder transfer: %.*s", (int)pathUtf8.size, (char*)pathUtf8.data);
    mmStackRewind(scratch, mark);
    result->badNameCount += 1;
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
        b32 isPathUsable = folderIsPathUsable(file->path);
        if (!isPathUsable)
        {
            folderLeaveOut(file->path, scratch, result);
        }
        else if (file->isDir)
        {
            b32 isFolderMade = remoteMakeLocalFolder(scratch, folder->localPath, file->path);
            result->failedCount += !isFolderMade;
        }
        else
        {
            folderQueueFile(folder, db, scratch, file->path, file->size, result);
        }
    }
}

// NOTE: Moves the files to upload to the front of the job's.
static void folderKeepUploads(const FolderTransfer* folder, MemoryStack* scratch, FolderTransferResult* result)
{
    result->isDirMarkerMissing = !folder->job.hasDirMarker;
    result->files = folder->job.files;
    for (u32 i = 0; i < folder->job.fileCount; i += 1)
    {
        RemoteTreeFile file = folder->job.files[i];
        b32 isPathUsable = folderIsPathUsable(file.path);
        if (!isPathUsable)
        {
            folderLeaveOut(file.path, scratch, result);
        }
        else if (!file.isDir || !file.isInS3)
        {
            result->files[result->fileCount] = file;
            result->fileCount += 1;
        }
    }
}

// NOTE: The folder's own name is part of its local path, which the caller built from it.
static b32 folderIsRemoteNameUsable(Str32 remotePath)
{
    Str32 parentPath = str32GetParentPath(remotePath);
    uptr nameStart = parentPath.size ? parentPath.size + 1 : 0;
    Str32 name =
    {
        .data = remotePath.data + nameStart,
        .size = remotePath.size - nameStart,
    };
    return folderIsPathUsable(name);
}

static void folderStart(FolderTransfer* folder, Scratch scratch, const TransferRemote* remotes, u32 remoteCount)
{
    RemoteTreeJob* job = &folder->job;
    b32 isUpload = folder->direction == TransferDirection_Upload;
    b32 isNameUsable = isUpload || folderIsRemoteNameUsable(folder->remotePath);
    const RemoteConnection* connection = xferFindConnection(remotes, remoteCount, folder->remoteName);
    if (!isNameUsable)
    {
        job->isFinished = 1;
        job->error = Str32Lit("its name can't be used on this PC");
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

FolderTransferResult folderUpdate(FolderTransfer* folder, TransferDb* db, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, f64 now)
{
    FolderTransferResult result = {0};
    if (folder->job.id && now - folder->lastPollTime < XFER_POLL_INTERVAL)
    {
        return result;
    }

    folder->lastPollTime = now;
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
        folderKeepUploads(folder, scratch.first, &result);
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
