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

// NOTE: folder, separator, path (its "/" replaced by separator) and suffix, on stack. Size 0 when stack is full.
static Str32 folderJoinPath(MemoryStack* stack, Str32 folder, u32 separator, Str32 path, Str32 suffix)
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

// NOTE: path is a subfolder's, from the folder, or empty for the folder itself.
static void folderQueueDirMarker(const FolderTransfer* folder, TransferDb* db, MemoryStack* scratch, Str32 path, FolderTransferResult* result)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    Str32 suffix = path.size ? Str32Lit("/.dir") : Str32Lit(".dir");
    Str32 remotePath = folderJoinPath(scratch, folder->remotePath, '/', path, suffix);
    b32 isQueued = tdbAppendPending(db, scratch, TransferDirection_Upload, RcloneExisting_Skip, folder->remoteName, remotePath,
        folder->dirMarkerPath, 0);
    folderCountQueued(result, isQueued);
    mmStackRewind(scratch, mark);
}

static void folderQueueFile(const FolderTransfer* folder, TransferDb* db, MemoryStack* scratch, Str32 path, i64 size, FolderTransferResult* result)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    Str32 remotePath = folderJoinPath(scratch, folder->remotePath, '/', path, Str32Lit(""));
    Str32 localPath = folderJoinPath(scratch, folder->localPath, '\\', path, Str32Lit(""));
    b32 isQueued = tdbAppendPending(db, scratch, folder->direction, folder->existing, folder->remoteName, remotePath, localPath,
        size > 0 ? (uptr)size : 0);
    folderCountQueued(result, isQueued);
    mmStackRewind(scratch, mark);
}

// NOTE: The listed paths start with the listed folder's own path, listedPathLength characters, and a "/".
static void folderQueueListing(const FolderTransfer* folder, TransferDb* db, MemoryStack* scratch, const RcloneListJob* job,
    uptr listedPathLength, FolderTransferResult* result)
{
    b32 isUpload = folder->direction == TransferDirection_Upload;
    if (isUpload)
    {
        folderQueueDirMarker(folder, db, scratch, Str32Lit(""), result);
    }
    else
    {
        b32 isFolderMade = rcMakeLocalFolder(scratch, folder->localPath, Str32Lit(""));
        if (!isFolderMade)
        {
            result->failedCount += 1;
            return;
        }
    }

    for (u32 i = 0; i < job->fileCount; i += 1)
    {
        const RcloneFile* file = &job->files[i];
        Str32 path = {0};
        if (file->path.size > listedPathLength)
        {
            path.data = file->path.data + listedPathLength + 1;
            path.size = file->path.size - listedPathLength - 1;
        }

        b32 isPathUsable = folderIsPathUsable(path);
        b32 isDirMarker = str32Equals(file->name, Str32Lit(".dir"));
        if (!isPathUsable)
        {
            MemoryStackMark mark = mmStackGetMark(scratch);
            Str8 pathUtf8 = utf8FromStr32(scratch, file->path);
            LogError("left out of the folder transfer: %.*s", (int)pathUtf8.size, (char*)pathUtf8.data);
            mmStackRewind(scratch, mark);
            result->badNameCount += 1;
        }
        else if (file->isDir && isUpload)
        {
            folderQueueDirMarker(folder, db, scratch, path, result);
        }
        else if (file->isDir)
        {
            b32 isFolderMade = rcMakeLocalFolder(scratch, folder->localPath, path);
            result->failedCount += !isFolderMade;
        }
        else if (!isDirMarker)
        {
            folderQueueFile(folder, db, scratch, path, file->size, result);
        }
    }
}

static uptr folderGetListedPathLength(const FolderTransfer* folder)
{
    if (folder->direction == TransferDirection_Download)
    {
        return folder->remotePath.size;
    }

    // NOTE: A local listing starts with the folder's name.
    uptr nameLength = 0;
    while (nameLength < folder->localPath.size)
    {
        u32 character = folder->localPath.data[folder->localPath.size - nameLength - 1];
        if (character == '\\' || character == '/')
        {
            break;
        }
        nameLength += 1;
    }
    return nameLength;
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

static void folderStartListing(const FolderTransfer* folder, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, RcloneListJob* job)
{
    if (folder->direction == TransferDirection_Upload)
    {
        rcListLocalTreeStart(scratch.first, scratch.second, folder->localPath, job);
        return;
    }

    RcloneS3Remote s3 = {0};
    b32 isNameUsable = folderIsRemoteNameUsable(folder->remotePath);
    b32 isRemoteFound = xferFindS3Remote(remotes, remoteCount, folder->remoteName, &s3);
    if (!isNameUsable)
    {
        job->finished = 1;
        job->error = Str32Lit("its name can't be used on this PC");
    }
    else if (!isRemoteFound)
    {
        job->finished = 1;
        job->error = Str32Lit("its remote was removed or renamed");
    }
    else
    {
        rcListRemoteTreeStart(scratch.first, scratch.second, &s3, folder->remotePath, job);
    }
}

FolderTransferResult folderUpdate(FolderTransfer* folder, TransferDb* db, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, f64 now)
{
    FolderTransferResult result = {0};
    if (folder->jobId && now - folder->lastPollTime < XFER_POLL_INTERVAL)
    {
        return result;
    }

    folder->lastPollTime = now;
    RcloneListJob job = {.id = folder->jobId};
    if (folder->jobId)
    {
        rcListPoll(scratch.first, scratch.second, &job);
    }
    else
    {
        folderStartListing(folder, scratch, remotes, remoteCount, &job);
    }
    folder->jobId = job.finished ? 0 : job.id;
    if (!job.finished)
    {
        return result;
    }

    result.isFinished = 1;
    result.error = job.error;
    if (!job.error.size)
    {
        uptr listedPathLength = folderGetListedPathLength(folder);
        folderQueueListing(folder, db, scratch.first, &job, listedPathLength, &result);
    }
    return result;
}

void folderCancel(FolderTransfer* folder, MemoryStack* scratch)
{
    if (folder->jobId)
    {
        rcJobStop(scratch, folder->jobId);
        folder->jobId = 0;
    }
}

#undef MM_SCOPE_NAME
