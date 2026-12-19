#define MM_SCOPE_NAME "Remote"

#include "RemoteFileSource.h"
#include "Rclone.h"
#include "Strings.h"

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
    RcloneS3Remote s3 =
    {
        .endpoint = remote->connection.endpoint,
        .region = remote->connection.region,
        .accessKeyId = remote->connection.accessKeyId,
        .secretAccessKey = remote->connection.secret,
    };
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

#undef MM_SCOPE_NAME
