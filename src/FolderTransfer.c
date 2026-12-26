#define MM_SCOPE_NAME "FolderTransfer"

#include "FolderTransfer.h"
#include "Strings.h"
#include "Utf8.h"

#include <stdlib.h>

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

// NOTE: file's path from the listed folder, whose own path has listedPathLength characters.
static Str32 folderGetPathInside(const RcloneFile* file, uptr listedPathLength)
{
    Str32 path = {0};
    if (file->path.size > listedPathLength)
    {
        path.data = file->path.data + listedPathLength + 1;
        path.size = file->path.size - listedPathLength - 1;
    }
    return path;
}

static void folderLeaveOut(const RcloneFile* file, MemoryStack* scratch, FolderTransferResult* result)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    Str8 path = utf8FromStr32(scratch, file->path);
    LogError("left out of the folder transfer: %.*s", (int)path.size, (char*)path.data);
    mmStackRewind(scratch, mark);
    result->badNameCount += 1;
}

static void folderQueueDownloads(const FolderTransfer* folder, TransferDb* db, MemoryStack* scratch, const RcloneListJob* job, FolderTransferResult* result)
{
    b32 isTargetMade = rcMakeLocalFolder(scratch, folder->localPath, Str32Lit(""));
    if (!isTargetMade)
    {
        result->failedCount += 1;
        return;
    }

    for (u32 i = 0; i < job->fileCount; i += 1)
    {
        const RcloneFile* file = &job->files[i];
        Str32 path = folderGetPathInside(file, folder->remotePath.size);
        b32 isPathUsable = folderIsPathUsable(path);
        if (!isPathUsable)
        {
            folderLeaveOut(file, scratch, result);
        }
        else if (file->isDir)
        {
            b32 isFolderMade = rcMakeLocalFolder(scratch, folder->localPath, path);
            result->failedCount += !isFolderMade;
        }
        else if (!str32Equals(file->name, Str32Lit(".dir")))
        {
            folderQueueFile(folder, db, scratch, path, file->size, result);
        }
    }
}

static int folderComparePaths(const void* left, const void* right)
{
    Str32 leftPath = ((const RcloneFile*)left)->path;
    Str32 rightPath = ((const RcloneFile*)right)->path;
    uptr commonSize = leftPath.size < rightPath.size ? leftPath.size : rightPath.size;
    for (uptr i = 0; i < commonSize; i += 1)
    {
        if (leftPath.data[i] != rightPath.data[i])
        {
            return leftPath.data[i] < rightPath.data[i] ? -1 : 1;
        }
    }
    return (leftPath.size > rightPath.size) - (leftPath.size < rightPath.size);
}

// NOTE: comparison's files are sorted by path. LocalOnly when path isn't in it.
static RcloneMatch folderFindMatch(const RcloneListJob* comparison, Str32 path)
{
    RcloneFile key =
    {
        .path = path,
    };
    const RcloneFile* found = 0;
    if (comparison->fileCount)
    {
        found = bsearch(&key, comparison->files, comparison->fileCount, sizeof(RcloneFile), folderComparePaths);
    }
    return found ? found->match : RcloneMatch_LocalOnly;
}

// NOTE: Keeps the listed files S3 doesn't have as they are, and the folders with no ".dir" there.
static void folderKeepUploads(const FolderTransfer* folder, MemoryStack* scratch, RcloneListJob* listing, RcloneListJob* comparison,
    FolderTransferResult* result)
{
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

    if (comparison->fileCount)
    {
        qsort(comparison->files, comparison->fileCount, sizeof(RcloneFile), folderComparePaths);
    }
    RcloneMatch ownMarkerMatch = folderFindMatch(comparison, Str32Lit(".dir"));
    result->isDirMarkerMissing = ownMarkerMatch == RcloneMatch_LocalOnly;
    result->files = listing->files;
    for (u32 i = 0; i < listing->fileCount; i += 1)
    {
        RcloneFile file = listing->files[i];
        Str32 path = folderGetPathInside(&file, nameLength);
        b32 isPathUsable = folderIsPathUsable(path);
        if (!isPathUsable)
        {
            folderLeaveOut(&file, scratch, result);
            continue;
        }
        if (!file.isDir && str32Equals(file.name, Str32Lit(".dir")))
        {
            continue;
        }

        MemoryStackMark mark = mmStackGetMark(scratch);
        Str32 comparedPath = file.isDir ? folderJoinPath(scratch, path, '/', Str32Lit(".dir"), Str32Lit("")) : path;
        file.path = path;
        file.match = folderFindMatch(comparison, comparedPath);
        mmStackRewind(scratch, mark);
        if (file.match == RcloneMatch_LocalOnly || (file.match == RcloneMatch_Differs && !file.isDir))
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

// NOTE: Uploads compare first, downloads list.
static void folderStart(const FolderTransfer* folder, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, RcloneListJob* job)
{
    RcloneS3Remote s3 = {0};
    b32 isUpload = folder->direction == TransferDirection_Upload;
    b32 isNameUsable = isUpload || folderIsRemoteNameUsable(folder->remotePath);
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
    else if (isUpload)
    {
        rcCompareStart(scratch.first, scratch.second, &s3, folder->localPath, folder->remotePath, job);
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
    b32 isUpload = folder->direction == TransferDirection_Upload;
    RcloneListJob job = {.id = folder->jobId};
    if (folder->jobId)
    {
        rcListPoll(scratch.first, scratch.second, &job);
    }
    else
    {
        folderStart(folder, scratch, remotes, remoteCount, &job);
    }
    if (isUpload && job.finished && !job.error.size && !folder->comparisonId)
    {
        // NOTE: The comparison gives no sizes and no empty folders: list the local folder too. rclone keeps the
        // finished comparison for a minute, so it is read with the listing.
        folder->comparisonId = job.id;
        rcListLocalTreeStart(scratch.first, scratch.second, folder->localPath, &job);
    }
    folder->jobId = job.finished ? 0 : job.id;
    if (!job.finished)
    {
        return result;
    }

    result.isFinished = 1;
    result.error = job.error;
    if (!job.error.size && isUpload)
    {
        RcloneListJob comparison = {.id = folder->comparisonId};
        rcListPoll(scratch.first, scratch.second, &comparison);
        result.error = comparison.error;
        if (!comparison.error.size)
        {
            folderKeepUploads(folder, scratch.first, &job, &comparison, &result);
        }
    }
    else if (!job.error.size)
    {
        folderQueueDownloads(folder, db, scratch.first, &job, &result);
    }
    folder->comparisonId = 0;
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
