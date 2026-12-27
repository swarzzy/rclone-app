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
    if (!remoteCopyText(&remote->stack, dirPath, &dirPathCopy))
    {
        remote->startError = Str32Lit("Out of memory for the listing.");
        return;
    }
    RcloneS3Remote s3 = remoteGetRcloneRemote(&remote->connection);
    RcloneListJob job = {0};
    rcListStart(remote->scratch, &remote->stack, &s3, dirPathCopy, &job);
    remote->jobId = job.id;
    if (job.finished)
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
        file->modifiedTime = rcloneFile->modifiedTime;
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
    RcloneListJob job = {.id = remote->jobId};
    if (remote->startError.size)
    {
        result.error = remote->startError;
    }
    else
    {
        rcListPoll(remote->scratch, &remote->stack, &job);
        if (!job.finished)
        {
            return result;
        }
        result.error = job.error;
    }
    remote->isListing = 0;
    remote->jobId = 0;
    result.isFinished = 1;
    if (!result.error.size && !remoteBuildListing(&remote->stack, &job, &result.listing))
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
    job->isFinished = rcloneJob->finished;
    job->error = rcloneJob->error;
    job->bytesDone = rcloneJob->bytesDone;
    job->bytesPerSecond = rcloneJob->bytesPerSecond;
}

void remoteStartDownload(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, Str32 localPath, RemoteExisting existing, RemoteCopyJob* job)
{
    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneCopyJob rcloneJob = {0};
    rcDownloadStart(scratch.first, scratch.second, &s3, remotePath, localPath, REMOTE_RCLONE_EXISTING[existing], &rcloneJob);
    remoteTakeCopyJob(&rcloneJob, job);
}

void remoteStartUpload(Scratch scratch, const RemoteConnection* connection, Str32 localPath, Str32 remotePath, RemoteExisting existing, RemoteCopyJob* job)
{
    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneCopyJob rcloneJob = {0};
    rcUploadStart(scratch.first, scratch.second, &s3, localPath, remotePath, REMOTE_RCLONE_EXISTING[existing], &rcloneJob);
    remoteTakeCopyJob(&rcloneJob, job);
}

void remotePollCopy(Scratch scratch, RemoteCopyJob* job)
{
    RcloneCopyJob rcloneJob = {.id = job->id};
    rcCopyPoll(scratch.first, scratch.second, &rcloneJob);
    remoteTakeCopyJob(&rcloneJob, job);
}

void remoteStopJob(MemoryStack* scratch, i64 jobId)
{
    rcJobStop(scratch, jobId);
}

static void remoteTakeStatReply(const RcloneListJob* rcloneJob, RemoteStatJob* job)
{
    job->id = rcloneJob->id;
    job->isFinished = rcloneJob->finished;
    job->error = rcloneJob->error;
    if (!rcloneJob->fileCount)
    {
        return;
    }

    const RcloneFile* file = &rcloneJob->files[0];
    job->version.size = file->size > 0 ? (uptr)file->size : 0;
    job->version.uploadTime = file->uploadTime;
    job->modifiedTime = file->storedModifiedTime;
    if (file->uploadTime <= 0)
    {
        // NOTE: Else it would look like no file and be replaced.
        job->error = Str32Lit("S3 doesn't say when the file was uploaded");
    }
}

void remoteStartStat(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, RemoteStatJob* job)
{
    RemoteStatJob none = {0};
    *job = none;
    RcloneS3Remote s3 = remoteGetRcloneRemote(connection);
    RcloneListJob rcloneJob = {0};
    rcStatStart(scratch.first, scratch.second, &s3, remotePath, &rcloneJob);
    remoteTakeStatReply(&rcloneJob, job);
}

void remotePollStat(Scratch scratch, RemoteStatJob* job)
{
    RcloneListJob rcloneJob = {.id = job->id};
    rcListPoll(scratch.first, scratch.second, &rcloneJob);
    remoteTakeStatReply(&rcloneJob, job);
}

static int remoteComparePaths(const void* left, const void* right)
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

// NOTE: comparison's files are sorted by path.
static const RcloneFile* remoteFindCompared(const RcloneListJob* comparison, Str32 path)
{
    RcloneFile key =
    {
        .path = path,
    };
    const RcloneFile* found = 0;
    if (comparison->fileCount)
    {
        found = bsearch(&key, comparison->files, comparison->fileCount, sizeof(RcloneFile), remoteComparePaths);
    }
    return found;
}

// NOTE: S3 has the file at path, the same or not.
static b32 remoteIsInS3(const RcloneListJob* comparison, Str32 path)
{
    const RcloneFile* compared = remoteFindCompared(comparison, path);
    return compared && compared->match != RcloneMatch_LocalOnly;
}

static RemoteMatch remoteGetMatch(MemoryStack* scratch, const RcloneListJob* comparison, Str32 path, b32 isDir)
{
    if (isDir)
    {
        MemoryStackMark mark = mmStackGetMark(scratch);
        Str32 end = Str32Lit("/.dir");
        Str32 markerPath =
        {
            .data = mmStackPushAligned(scratch, (path.size + end.size) * sizeof(u32), _Alignof(u32)),
        };
        if (markerPath.data)
        {
            memcpy(markerPath.data, path.data, path.size * sizeof(u32));
            memcpy(markerPath.data + path.size, end.data, end.size * sizeof(u32));
            markerPath.size = path.size + end.size;
        }
        b32 hasMarker = remoteIsInS3(comparison, markerPath);
        mmStackRewind(scratch, mark);
        return hasMarker ? RemoteMatch_Same : RemoteMatch_LocalOnly;
    }

    const RcloneFile* compared = remoteFindCompared(comparison, path);
    if (compared && compared->match == RcloneMatch_Same)
    {
        return RemoteMatch_Same;
    }
    return compared && compared->match == RcloneMatch_Differs ? RemoteMatch_Differs : RemoteMatch_LocalOnly;
}

// NOTE: listing's paths start with the folder's own path, rootLength characters, and a "/". comparison is 0 for a listing
// alone.
static void remoteBuildTree(Scratch scratch, const RcloneListJob* listing, const RcloneListJob* comparison, uptr rootLength, RemoteTreeJob* job)
{
    job->files = mmStackPushAligned(scratch.second, listing->fileCount * sizeof(RemoteTreeFile), _Alignof(RemoteTreeFile));
    if (listing->fileCount && !job->files)
    {
        job->error = Str32Lit("Out of memory for the listing.");
        return;
    }
    if (comparison)
    {
        job->hasDirMarker = remoteIsInS3(comparison, Str32Lit(".dir"));
    }
    for (u32 i = 0; i < listing->fileCount; i += 1)
    {
        const RcloneFile* listed = &listing->files[i];
        if (!listed->isDir && str32Equals(listed->name, Str32Lit(".dir")))
        {
            continue;
        }
        RemoteTreeFile file =
        {
            .isDir = listed->isDir,
            .size = !listed->isDir && listed->size > 0 ? (uptr)listed->size : 0,
        };
        if (listed->path.size > rootLength)
        {
            file.path.data = listed->path.data + rootLength + 1;
            file.path.size = listed->path.size - rootLength - 1;
        }
        if (comparison)
        {
            file.match = remoteGetMatch(scratch.first, comparison, file.path, file.isDir);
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

// NOTE: rclone's comparison gives no sizes and no empty folders, so once it finished the local folder is listed too.
// rclone keeps the finished comparison for a minute: it is read again with the listing.
static void remoteTakeTreeReply(Scratch scratch, RcloneListJob* rcloneJob, RemoteTreeJob* job)
{
    b32 isComparison = job->localPath.size != 0;
    if (isComparison && rcloneJob->finished && !rcloneJob->error.size && !job->comparisonId)
    {
        job->comparisonId = rcloneJob->id;
        rcListLocalTreeStart(scratch.first, scratch.second, job->localPath, rcloneJob);
    }
    job->id = rcloneJob->finished ? 0 : rcloneJob->id;
    job->isFinished = rcloneJob->finished;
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
    RcloneListJob comparison = {.id = job->comparisonId};
    rcListPoll(scratch.first, scratch.second, &comparison);
    job->error = comparison.error;
    if (!job->error.size)
    {
        if (comparison.fileCount)
        {
            qsort(comparison.files, comparison.fileCount, sizeof(RcloneFile), remoteComparePaths);
        }
        // NOTE: A local listing's paths start with the folder's name.
        uptr nameLength = remoteGetLocalNameLength(job->localPath);
        remoteBuildTree(scratch, rcloneJob, &comparison, nameLength, job);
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
    rcCompareStart(scratch.first, scratch.second, &s3, localPath, remotePath, &rcloneJob);
    remoteTakeTreeReply(scratch, &rcloneJob, job);
}

void remotePollTree(Scratch scratch, RemoteTreeJob* job)
{
    RcloneListJob rcloneJob = {.id = job->id};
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
