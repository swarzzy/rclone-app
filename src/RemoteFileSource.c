#define MM_SCOPE_NAME "Remote"

#include "RemoteFileSource.h"
#include "Rclone.h"
#include "Strings.h"

#include <stdlib.h>
#include <string.h>

// NOTE: Copies text onto the stack. 0 when it doesn't fit.
static b32 remoteCopyText(MemoryStack* stack, Str32 text, Str32* copy)
{
    Str32 empty = {0};
    *copy = empty;
    if (!text.size)
    {
        return 1;
    }

    copy->data = mmStackPushAligned(stack, text.size * sizeof(u32), _Alignof(u32));
    if (!copy->data)
    {
        return 0;
    }

    // NOTE: memmove: the text can be a slice of the previous listing, where the copy goes.
    memmove(copy->data, text.data, text.size * sizeof(u32));
    copy->size = text.size;
    return 1;
}

static RcloneS3Remote remoteGetRcloneRemote(const RemoteConnection* connection)
{
    RcloneS3Remote s3 =
    {
        .endpoint = connection->endpoint,
        .region = connection->region,
        .accessKeyId = connection->accessKeyId,
        .secretAccessKey = connection->secret,
    };
    return s3;
}

void remoteCreate(RemoteFileSource* remote, MemoryStack stack, MemoryStack* scratch)
{
    RemoteFileSource emptyRemote = {0};
    *remote = emptyRemote;
    remote->stack = stack;
    remote->scratch = scratch;
    remote->connectionStart = mmStackGetMark(&remote->stack);
    remote->listingStart = remote->connectionStart;
}

b32 remoteHasEmptyPathPart(Str32 path)
{
    return rcHasEmptyPathPart(path);
}

void remoteSetConnection(RemoteFileSource* remote, const RemoteConnection* connection)
{
    remoteCancelListDir(remote);
    mmStackRewind(&remote->stack, remote->connectionStart);
    mmStackGetMarkNamed(&remote->stack, "remote connection");

    RemoteConnection* copy = &remote->connection;
    b32 isCopied = remoteCopyText(&remote->stack, connection->endpoint, &copy->endpoint) &&
        remoteCopyText(&remote->stack, connection->region, &copy->region) &&
        remoteCopyText(&remote->stack, connection->accessKeyId, &copy->accessKeyId) &&
        remoteCopyText(&remote->stack, connection->secret, &copy->secret);

    if (!isCopied)
    {
        // NOTE: Settings are at most a few KB, so this is a programmer error: a stack too small for them.
        InvalidPath;
        RemoteConnection none = {0};
        *copy = none;
    }

    remote->listingStart = mmStackGetMark(&remote->stack);
}

void remoteStartListDir(RemoteFileSource* remote, Str32 dirPath)
{
    remoteCancelListDir(remote);
    mmStackRewind(&remote->stack, remote->listingStart);
    mmStackGetMarkNamed(&remote->stack, "directory listing");

    Str32 noError = {0};
    remote->startError = noError;
    remote->isListing = 1;

    Str32 dirPathCopy = {0};
    b32 isCopied = remoteCopyText(&remote->stack, dirPath, &dirPathCopy);
    if (!isCopied)
    {
        remote->startError = Str32Lit("Out of memory for the listing.");
        return;
    }

    // NOTE: No listing gives such a path, so it is the remote's Bucket, edited by hand. rclone lists "bucket/" as empty.
    b32 hasEmptyPart = rcHasEmptyPathPart(dirPathCopy);
    if (hasEmptyPart)
    {
        remote->startError = Str32Lit("The remote's Bucket has an empty folder name");
        return;
    }

    RcloneS3Remote s3 = remoteGetRcloneRemote(&remote->connection);
    RcloneListJob job = {0};
    rcListStart(remote->scratch, &remote->stack, &s3, dirPathCopy, &job);

    remote->jobId = job.id;
    if (job.isFinished)
    {
        remote->startError = job.error;
    }
}

void remoteCancelListDir(RemoteFileSource* remote)
{
    if (remote->isListing && remote->jobId)
    {
        rcJobStop(remote->scratch, remote->jobId);
    }
    remote->isListing = 0;
    remote->jobId = 0;
}

// NOTE: rclone's files are directories first. The listing's arrays go on the stack after them.
static b32 remoteBuildListing(MemoryStack* stack, RcloneListJob* job, RemoteListing* listing)
{
    u32 dirCount = 0;
    while (dirCount < job->fileCount && job->files[dirCount].isDir)
    {
        dirCount += 1;
    }
    u32 fileCount = job->fileCount - dirCount;

    if (job->fileCount * sizeof(RemoteFile) > Kilobytes(1))
    {
        mmStackGetMarkNamed(stack, "listing entries");
    }
    listing->childDirNames = mmStackPushAligned(stack, dirCount * sizeof(Str32), _Alignof(Str32));
    listing->files = mmStackPushAligned(stack, fileCount * sizeof(RemoteFile), _Alignof(RemoteFile));

    if ((dirCount && !listing->childDirNames) || (fileCount && !listing->files))
    {
        return 0;
    }

    for (u32 i = 0; i < dirCount; i += 1)
    {
        listing->childDirNames[i] = job->files[i].path;
    }

    listing->childDirCount = dirCount;

    for (u32 i = dirCount; i < job->fileCount; i += 1)
    {
        RcloneFile* rcloneFile = &job->files[i];
        if (str32Equals(rcloneFile->name, Str32Lit(".dir")))
        {
            listing->hasDirMarker = 1;
            continue;
        }
        RemoteFile* file = &listing->files[listing->fileCount];
        file->key = rcloneFile->path;
        file->size = rcloneFile->size > 0 ? (uptr)rcloneFile->size : 0;
        file->modifiedTimeSeconds = rcloneFile->modifiedTimeSeconds;
        listing->fileCount += 1;
    }
    return 1;
}

RemoteListDirResult remotePollListDir(RemoteFileSource* remote)
{
    RemoteListDirResult result = {0};
    if (!remote->isListing)
    {
        return result;
    }

    RcloneListJob job =
    {
        .id = remote->jobId,
    };
    if (remote->startError.size)
    {
        result.error = remote->startError;
    }
    else
    {
        rcListPoll(remote->scratch, &remote->stack, &job);
        if (!job.isFinished)
        {
            return result;
        }
        result.error = job.error;
    }

    remote->isListing = 0;
    remote->jobId = 0;
    result.isFinished = 1;

    b32 isBuilt = !result.error.size && remoteBuildListing(&remote->stack, &job, &result.listing);
    if (!result.error.size && !isBuilt)
    {
        RemoteListing emptyListing = {0};
        result.listing = emptyListing;
        result.error = Str32Lit("Out of memory for the listing.");
    }
    return result;
}

static const RcloneExisting REMOTE_RCLONE_EXISTING[RemoteExisting_Count] =
{
    [RemoteExisting_Overwrite] = RcloneExisting_Overwrite,
    [RemoteExisting_Skip] = RcloneExisting_Skip,
    [RemoteExisting_Fail] = RcloneExisting_Fail,
};

static void remoteTakeCopyJob(const RcloneCopyJob* rcloneJob, RemoteCopyJob* job)
{
    job->id = rcloneJob->id;
    job->isFinished = rcloneJob->isFinished;
    job->error = rcloneJob->error;
    job->bytesDone = rcloneJob->bytesDone;
    job->bytesPerSecond = rcloneJob->bytesPerSecond;
}

void remoteStartDownload(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, Str32 localPath,
    RemoteExisting existing, RemoteCopyJob* job)
{
    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneCopyJob rcloneJob = {0};
    rcDownloadStart(scratch.first, scratch.second, &s3, remotePath, localPath, REMOTE_RCLONE_EXISTING[existing], &rcloneJob);
    remoteTakeCopyJob(&rcloneJob, job);
}

void remoteStartUpload(Scratch scratch, const RemoteConnection* connection, Str32 localPath, Str32 remotePath,
    RemoteExisting existing, RemoteCopyJob* job)
{
    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneCopyJob rcloneJob = {0};
    rcUploadStart(scratch.first, scratch.second, &s3, localPath, remotePath, REMOTE_RCLONE_EXISTING[existing], &rcloneJob);
    remoteTakeCopyJob(&rcloneJob, job);
}

void remotePollCopy(Scratch scratch, RemoteCopyJob* job)
{
    RcloneCopyJob rcloneJob =
    {
        .id = job->id,
    };
    rcCopyPoll(scratch.first, scratch.second, &rcloneJob);
    remoteTakeCopyJob(&rcloneJob, job);
}

void remoteStopJob(MemoryStack* scratch, i64 jobId)
{
    rcJobStop(scratch, jobId);
}

static void remoteTakeFileLookupReply(const RcloneListJob* rcloneJob, RemoteFileLookupJob* job)
{
    job->id = rcloneJob->id;
    job->isFinished = rcloneJob->isFinished;
    job->error = rcloneJob->error;
    if (!rcloneJob->fileCount)
    {
        return;
    }

    const RcloneFile* file = &rcloneJob->files[0];
    job->version.size = file->size > 0 ? (uptr)file->size : 0;
    job->version.uploadTimeSeconds = file->uploadTimeSeconds;
    job->modifiedTime100ns = file->storedModifiedTime100ns;
    if (file->uploadTimeSeconds <= 0)
    {
        // NOTE: Else it would look like no file and be replaced.
        job->error = Str32Lit("S3 doesn't say when the file was uploaded");
    }
}

void remoteStartFileLookup(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, RemoteFileLookupJob* job)
{
    RemoteFileLookupJob none = {0};
    *job = none;
    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneListJob rcloneJob = {0};
    rcStatStart(scratch.first, scratch.second, &s3, remotePath, &rcloneJob);
    remoteTakeFileLookupReply(&rcloneJob, job);
}

void remotePollFileLookup(Scratch scratch, RemoteFileLookupJob* job)
{
    RcloneListJob rcloneJob =
    {
        .id = job->id,
    };
    rcListPoll(scratch.first, scratch.second, &rcloneJob);
    remoteTakeFileLookupReply(&rcloneJob, job);
}

static void remoteTakeDeleteReply(const RcloneListJob* rcloneJob, RemoteDeleteJob* job)
{
    job->id = rcloneJob->id;
    job->isFinished = rcloneJob->isFinished;
    job->error = rcloneJob->error;

    // NOTE: Somebody else deleted the file first.
    if (str32Equals(job->error, Str32Lit("object not found")))
    {
        Str32 noError = {0};
        job->error = noError;
    }
}

void remoteStartDeleteFile(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, RemoteDeleteJob* job)
{
    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneListJob rcloneJob = {0};
    rcDeleteFileStart(scratch.first, scratch.second, &s3, remotePath, &rcloneJob);
    remoteTakeDeleteReply(&rcloneJob, job);
}

void remoteStartDeleteFolder(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, RemoteDeleteJob* job)
{
    // NOTE: An S3 key can have an empty part: "a//x.txt" is listed as a folder without a name in "a", at "a/". rclone trims
    // the "/" and would delete everything in "a", or in the whole bucket.
    if (!remotePath.size || remotePath.data[remotePath.size - 1] == '/')
    {
        RemoteDeleteJob refused =
        {
            .isFinished = 1,
            .error = Str32Lit("A folder without a name can't be deleted"),
        };
        *job = refused;
        return;
    }

    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneListJob rcloneJob = {0};
    rcDeleteFolderStart(scratch.first, scratch.second, &s3, remotePath, &rcloneJob);
    remoteTakeDeleteReply(&rcloneJob, job);
}

void remotePollDelete(Scratch scratch, RemoteDeleteJob* job)
{
    RcloneListJob rcloneJob =
    {
        .id = job->id,
    };
    rcListPoll(scratch.first, scratch.second, &rcloneJob);
    remoteTakeDeleteReply(&rcloneJob, job);
}

static int remoteComparePaths(const void* left, const void* right)
{
    Str32 leftPath = ((const RcloneFile*)left)->path;
    Str32 rightPath = ((const RcloneFile*)right)->path;
    uptr commonLength = leftPath.size < rightPath.size ? leftPath.size : rightPath.size;
    for (uptr i = 0; i < commonLength; i += 1)
    {
        if (leftPath.data[i] != rightPath.data[i])
        {
            return leftPath.data[i] < rightPath.data[i] ? -1 : 1;
        }
    }
    return (leftPath.size > rightPath.size) - (leftPath.size < rightPath.size);
}

// NOTE: Leaves only the listing's files, sorted by path, their paths from the listed folder on: they start with its own
// path, rootLength characters, and a "/".
static void remoteSortFiles(RcloneListJob* listing, uptr rootLength)
{
    u32 fileCount = 0;
    for (u32 i = 0; i < listing->fileCount; i += 1)
    {
        RcloneFile file = listing->files[i];
        if (!file.isDir && file.path.size > rootLength)
        {
            file.path.data += rootLength + 1;
            file.path.size -= rootLength + 1;
            listing->files[fileCount] = file;
            fileCount += 1;
        }
    }
    listing->fileCount = fileCount;
    if (fileCount)
    {
        qsort(listing->files, fileCount, sizeof(RcloneFile), remoteComparePaths);
    }
}

static b32 remoteIsDirMarker(const RcloneFile* file)
{
    return !file->isDir && str32Equals(file->name, Str32Lit(".dir"));
}

// NOTE: Sorts the listing by path and drops every ".dir", so a folder with nothing else in it counts as empty.
static void remoteSortLocalFiles(RcloneListJob* listing)
{
    u32 fileCount = 0;
    for (u32 i = 0; i < listing->fileCount; i += 1)
    {
        RcloneFile file = listing->files[i];
        if (!remoteIsDirMarker(&file))
        {
            listing->files[fileCount] = file;
            fileCount += 1;
        }
    }
    listing->fileCount = fileCount;
    if (fileCount)
    {
        qsort(listing->files, fileCount, sizeof(RcloneFile), remoteComparePaths);
    }
}

// NOTE: remoteFiles went through remoteSortFiles.
static b32 remoteIsInS3(const RcloneListJob* remoteFiles, Str32 path)
{
    RcloneFile key =
    {
        .path = path,
    };
    return remoteFiles->fileCount && bsearch(&key, remoteFiles->files, remoteFiles->fileCount, sizeof(RcloneFile), remoteComparePaths);
}

// NOTE: For bsearch: folder's path ends in "/" and matches every file below it.
static int remoteCompareFolderToFile(const void* folder, const void* file)
{
    Str32 folderPath = ((const RcloneFile*)folder)->path;
    Str32 filePath = ((const RcloneFile*)file)->path;
    return str32StartsWith(filePath, folderPath) ? 0 : remoteComparePaths(folder, file);
}

// NOTE: listing is sorted by path.
static b32 remoteIsFolderEmpty(MemoryStack* scratch, const RcloneListJob* listing, Str32 path)
{
    if (!listing->fileCount)
    {
        return 1;
    }

    MemoryStackMark mark = mmStackGetMark(scratch);

    RcloneFile key =
    {
        .path = str32Concat(scratch, path, Str32Lit("/")),
    };
    b32 isEmpty = !bsearch(&key, listing->files, listing->fileCount, sizeof(RcloneFile), remoteCompareFolderToFile);
    mmStackRewind(scratch, mark);
    return isEmpty;
}

// NOTE: listing's paths start with the folder's own path, rootLength characters, and a "/". remoteFiles is 0 for a
// listing alone; else listing went through remoteSortLocalFiles and remoteFiles through remoteSortFiles.
static void remoteBuildTree(Scratch scratch, const RcloneListJob* listing, const RcloneListJob* remoteFiles, uptr rootLength,
    RemoteTreeJob* job)
{
    if (listing->fileCount * sizeof(RemoteTreeFile) > Kilobytes(1))
    {
        mmStackGetMarkNamed(scratch.second, "folder files");
    }
    job->files = mmStackPushAligned(scratch.second, listing->fileCount * sizeof(RemoteTreeFile), _Alignof(RemoteTreeFile));
    if (listing->fileCount && !job->files)
    {
        job->error = Str32Lit("Out of memory for the listing.");
        return;
    }

    if (remoteFiles)
    {
        job->needsDirMarker = !listing->fileCount && !remoteFiles->fileCount;
    }

    for (u32 i = 0; i < listing->fileCount; i += 1)
    {
        const RcloneFile* listed = &listing->files[i];
        if (remoteIsDirMarker(listed))
        {
            continue;
        }

        RemoteTreeFile file =
        {
            .isDir = listed->isDir,
            .size = !listed->isDir && listed->size > 0 ? (uptr)listed->size : 0,
            .modifiedTime100ns = listed->modifiedTime100ns,
        };

        if (listed->path.size > rootLength)
        {
            file.path.data = listed->path.data + rootLength + 1;
            file.path.size = listed->path.size - rootLength - 1;
        }

        if (remoteFiles && file.isDir)
        {
            b32 isLocalEmpty = remoteIsFolderEmpty(scratch.first, listing, listed->path);
            b32 isRemoteEmpty = remoteIsFolderEmpty(scratch.first, remoteFiles, file.path);
            file.needsDirMarker = isLocalEmpty && isRemoteEmpty;
        }
        else if (remoteFiles)
        {
            file.isInS3 = remoteIsInS3(remoteFiles, file.path);
        }

        job->files[job->fileCount] = file;
        job->fileCount += 1;
    }
}

// NOTE: The last part of a local path.
static uptr remoteGetLocalNameLength(Str32 localPath)
{
    uptr length = 0;
    while (length < localPath.size)
    {
        u32 character = localPath.data[localPath.size - length - 1];
        if (character == '\\' || character == '/')
        {
            break;
        }
        length += 1;
    }
    return length;
}

// NOTE: A comparison lists the folder in S3, then the local one. rclone keeps the finished first listing for a minute: it is
// read again with the second.
static void remoteTakeTreeReply(Scratch scratch, RcloneListJob* rcloneJob, RemoteTreeJob* job)
{
    b32 isComparison = job->localPath.size != 0;
    if (isComparison && rcloneJob->isFinished && !rcloneJob->error.size && !job->remoteListId)
    {
        job->remoteListId = rcloneJob->id;
        RcloneListJob localJob = {0};
        rcListLocalTreeStart(scratch.first, scratch.second, job->localPath, &localJob);
        *rcloneJob = localJob;
    }

    job->id = rcloneJob->isFinished ? 0 : rcloneJob->id;
    job->isFinished = rcloneJob->isFinished;
    job->error = rcloneJob->error;
    if (!job->isFinished || job->error.size)
    {
        return;
    }

    if (!isComparison)
    {
        remoteBuildTree(scratch, rcloneJob, 0, job->remotePath.size, job);
        return;
    }

    RcloneListJob remoteFiles =
    {
        .id = job->remoteListId,
    };
    rcListPoll(scratch.first, scratch.second, &remoteFiles);
    job->error = remoteFiles.error;

    if (!job->error.size)
    {
        remoteSortFiles(&remoteFiles, job->remotePath.size);
        remoteSortLocalFiles(rcloneJob);
        // NOTE: A local listing's paths start with the folder's name.
        uptr nameLength = remoteGetLocalNameLength(job->localPath);
        remoteBuildTree(scratch, rcloneJob, &remoteFiles, nameLength, job);
    }
}

void remoteStartListTree(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, RemoteTreeJob* job)
{
    RemoteTreeJob started =
    {
        .remotePath = remotePath,
    };
    *job = started;

    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneListJob rcloneJob = {0};
    rcListRemoteTreeStart(scratch.first, scratch.second, &s3, remotePath, &rcloneJob);
    remoteTakeTreeReply(scratch, &rcloneJob, job);
}

void remoteStartCompareTree(Scratch scratch, const RemoteConnection* connection, Str32 localPath, Str32 remotePath, RemoteTreeJob* job)
{
    RemoteTreeJob started =
    {
        .localPath = localPath,
        .remotePath = remotePath,
    };
    *job = started;

    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneListJob rcloneJob = {0};
    rcListRemoteTreeStart(scratch.first, scratch.second, &s3, remotePath, &rcloneJob);
    remoteTakeTreeReply(scratch, &rcloneJob, job);
}

void remotePollTree(Scratch scratch, RemoteTreeJob* job)
{
    RcloneListJob rcloneJob =
    {
        .id = job->id,
    };
    rcListPoll(scratch.first, scratch.second, &rcloneJob);
    remoteTakeTreeReply(scratch, &rcloneJob, job);
}

void remoteCancelTree(MemoryStack* scratch, RemoteTreeJob* job)
{
    if (job->id)
    {
        rcJobStop(scratch, job->id);
        job->id = 0;
    }
}

b32 remoteMakeLocalFolder(MemoryStack* scratch, Str32 root, Str32 path)
{
    return rcMakeLocalFolder(scratch, root, path);
}

#undef MM_SCOPE_NAME
