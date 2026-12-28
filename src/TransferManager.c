#define MM_SCOPE_NAME "TransferManager"

#include "TransferManager.h"
#include "Strings.h"
#include "Utf8.h"

// NOTE: index counts from the running transfer.
static TransferRecord* xferGetSlot(TransferManager* manager, u32 index)
{
    Assert(index < XFER_SLOT_COUNT);
    return &manager->slots[(manager->firstSlot + index) % XFER_SLOT_COUNT];
}

const RemoteConnection* xferFindConnection(const TransferRemote* remotes, u32 remoteCount, Str32 name)
{
    for (u32 i = 0; i < remoteCount; i += 1)
    {
        if (str32Equals(remotes[i].name, name))
        {
            return &remotes[i].connection;
        }
    }
    return 0;
}

// NOTE: Moves the first slot to done, or to failed with its error logged. One that was canceled and stopped just leaves,
// one that was stopped for a pause stays the first.
static void xferRetireFirst(TransferManager* manager, TransferDb* db, MemoryStack* scratch, Str32 error)
{
    TransferRecord* record = xferGetSlot(manager, 0);
    b32 isKept = error.size && manager->isStoppingForPause && !manager->isCanceling;
    if (!error.size)
    {
        tdbAppendDone(db, scratch, record);
        manager->hasUploadSucceeded |= record->direction == TransferDirection_Upload;
    }
    else if (!manager->isCanceling && !isKept)
    {
        MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer error");
        Str8 remotePath = tdbGetRemotePath(record);
        Str8 errorUtf8 = utf8FromStr32(scratch, error);
        LogError("transfer of %.*s failed: %.*s", (int)remotePath.size, (char*)remotePath.data, (int)errorUtf8.size, (char*)errorUtf8.data);
        mmStackRewind(scratch, mark);
        tdbAppendFailed(db, scratch, record, error);
    }

    manager->jobId = 0;
    manager->isChecking = 0;
    manager->isCanceling = 0;
    manager->isStoppingForPause = 0;

    if (!isKept)
    {
        manager->firstSlot = (manager->firstSlot + 1) % XFER_SLOT_COUNT;
        manager->usedSlotCount -= 1;
    }
}

// NOTE: Keeps a running job's id and progress.
static void xferTakeJobReply(TransferManager* manager, TransferDb* db, MemoryStack* scratch, const RemoteCopyJob* job)
{
    if (job->isFinished)
    {
        xferRetireFirst(manager, db, scratch, job->error);
        return;
    }

    TransferRecord* record = xferGetSlot(manager, 0);
    manager->jobId = job->id;
    manager->bytesDone = job->bytesDone < record->size ? job->bytesDone : record->size;
    manager->bytesPerSecond = job->bytesPerSecond;
}

b32 xferIsDownloadAllowed(Str32 remotePath, Str32 localPath)
{
    // NOTE: In a local path these would only separate folders.
    for (uptr i = 0; i < remotePath.size; i += 1)
    {
        b32 isEmptyPart = i && remotePath.data[i] == '/' && remotePath.data[i - 1] == '/';
        if (remotePath.data[i] == '\\' || isEmptyPart)
        {
            return 0;
        }
    }

    // NOTE: From behind the drive, "C:". Windows drops a dot or space at the end of a name, and ".." is the parent folder.
    for (uptr i = 2; i < localPath.size; i += 1)
    {
        u32 character = localPath.data[i];
        b32 isNameEnd = i + 1 == localPath.size || localPath.data[i + 1] == '\\';

        b32 isForbidden = character < ' ' || character == '<' || character == '>' || character == ':' || character == '"' ||
            character == '|' || character == '?' || character == '*';
        if (isForbidden || (isNameEnd && (character == '.' || character == ' ')))
        {
            return 0;
        }
    }
    return 1;
}

static void xferStartCopy(TransferManager* manager, TransferDb* db, Scratch scratch, const RemoteConnection* connection)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch.first, "transfer start");
    const TransferRecord* record = xferGetSlot(manager, 0);
    Str8 remotePathUtf8 = tdbGetRemotePath(record);
    Str8 localPathUtf8 = tdbGetLocalPath(record);
    Str32 remotePath = utf8ToStr32(scratch.first, remotePathUtf8);
    Str32 localPath = utf8ToStr32(scratch.first, localPathUtf8);
    b32 isDownloadAllowed = xferIsDownloadAllowed(remotePath, localPath);
    RemoteCopyJob job = {0};
    if (record->direction == TransferDirection_Upload)
    {
        remoteStartUpload(scratch, connection, localPath, remotePath, record->existing, &job);
    }
    else if (isDownloadAllowed)
    {
        remoteStartDownload(scratch, connection, remotePath, localPath, record->existing, &job);
    }
    else
    {
        job.isFinished = 1;
        job.error = Str32Lit("Windows doesn't allow this file name");
    }

    xferTakeJobReply(manager, db, scratch.first, &job);
    mmStackRewind(scratch.first, mark);
}

// NOTE: The file in S3 is the local one: an upload that was done just as the app closed, for one.
b32 xferIsLocalFileSameAsRemote(SysFileInfo localFile, const RemoteFileLookupJob* remoteLookup)
{
    return localFile.doesExist && remoteLookup->modifiedTime100ns && remoteLookup->modifiedTime100ns == localFile.modifiedTime100ns &&
        remoteLookup->version.size == localFile.size;
}

// NOTE: Not the file the user chose, or gone.
static b32 xferWasLocalFileChanged(SysFileInfo local, const TransferRecord* record)
{
    b32 isUnchanged = local.doesExist && local.modifiedTime100ns == record->localModifiedTime100ns && local.size == record->size;
    return record->localModifiedTime100ns && !isUnchanged;
}

static void xferTakeCheckReply(TransferManager* manager, TransferDb* db, Scratch scratch, const RemoteConnection* connection,
    const RemoteFileLookupJob* job)
{
    if (!job->isFinished)
    {
        manager->jobId = job->id;
        manager->isChecking = 1;
        return;
    }

    manager->isChecking = 0;

    const TransferRecord* record = xferGetSlot(manager, 0);
    RemoteVersion replaced = record->replacedVersion;
    Str8 localPath = tdbGetLocalPath(record);
    SysFileInfo local = sysGetFileInfo(scratch.first, localPath);
    b32 isUnchanged = job->version.uploadTimeSeconds == replaced.uploadTimeSeconds && job->version.size == replaced.size;
    b32 wasLocalFileChanged = xferWasLocalFileChanged(local, record);
    b32 isSameFile = xferIsLocalFileSameAsRemote(local, job);

    Str32 noError = {0};
    if (manager->isCanceling || manager->isStoppingForPause)
    {
        xferRetireFirst(manager, db, scratch.first, Str32Lit("stopped"));
    }
    else if (job->error.size)
    {
        xferRetireFirst(manager, db, scratch.first, job->error);
    }
    else if (wasLocalFileChanged)
    {
        xferRetireFirst(manager, db, scratch.first, Str32Lit("The local file was changed"));
    }
    else if (isUnchanged || !job->version.uploadTimeSeconds)
    {
        xferStartCopy(manager, db, scratch, connection);
    }
    else if (isSameFile)
    {
        xferRetireFirst(manager, db, scratch.first, noError);
    }
    else
    {
        xferRetireFirst(manager, db, scratch.first, Str32Lit("The file in S3 was changed by someone else"));
    }
}

// NOTE: Starts the first slot, or asks how its job is doing. Errors live on scratch.second until they are saved.
static void xferUpdateFirst(TransferManager* manager, TransferDb* db, Scratch scratch, const TransferRemote* remotes, u32 remoteCount)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch.first, "transfer remote");
    MemoryStackMark errorMark = mmStackGetMarkNamed(scratch.second, "transfer error");
    const TransferRecord* record = xferGetSlot(manager, 0);
    Str8 remoteNameUtf8 = tdbGetRemoteName(record);
    Str8 remotePathUtf8 = tdbGetRemotePath(record);
    Str32 remoteName = utf8ToStr32(scratch.first, remoteNameUtf8);
    Str32 remotePath = utf8ToStr32(scratch.first, remotePathUtf8);
    const RemoteConnection* connection = xferFindConnection(remotes, remoteCount, remoteName);

    b32 needsCheck = record->direction == TransferDirection_Upload && record->existing != RemoteExisting_Skip;
    b32 isCopying = manager->jobId && !manager->isChecking;
    if (isCopying)
    {
        RemoteCopyJob job =
        {
            .id = manager->jobId,
        };
        remotePollCopy(scratch, &job);
        xferTakeJobReply(manager, db, scratch.first, &job);
    }
    else if (!connection)
    {
        xferRetireFirst(manager, db, scratch.first, Str32Lit("its remote was removed or renamed"));
    }
    else if (needsCheck)
    {
        RemoteFileLookupJob job =
        {
            .id = manager->jobId,
        };
        if (job.id)
        {
            remotePollFileLookup(scratch, &job);
        }
        else
        {
            manager->bytesDone = 0;
            manager->bytesPerSecond = 0;
            remoteStartFileLookup(scratch, connection, remotePath, &job);
        }
        xferTakeCheckReply(manager, db, scratch, connection, &job);
    }
    else
    {
        xferStartCopy(manager, db, scratch, connection);
    }

    mmStackRewind(scratch.second, errorMark);
    mmStackRewind(scratch.first, mark);
}

static b32 xferHasUpload(TransferManager* manager)
{
    for (u32 i = 0; i < manager->usedSlotCount; i += 1)
    {
        const TransferRecord* record = xferGetSlot(manager, i);
        if (record->direction == TransferDirection_Upload)
        {
            return 1;
        }
    }
    return 0;
}

TransferUpdateResult xferUpdate(TransferManager* manager, TransferDb* db, Scratch scratch, const TransferRemote* remotes,
    u32 remoteCount, f64 nowSeconds)
{
    if (manager->jobId && nowSeconds - manager->lastPollSeconds >= XFER_POLL_INTERVAL_SECONDS)
    {
        manager->lastPollSeconds = nowSeconds;
        xferUpdateFirst(manager, db, scratch, remotes, remoteCount);
    }

    b32 hasPending = 1;
    while (hasPending && manager->usedSlotCount < XFER_SLOT_COUNT)
    {
        TransferRecord* freeSlot = xferGetSlot(manager, manager->usedSlotCount);
        hasPending = tdbReadNextPending(db, scratch.first, freeSlot);
        manager->usedSlotCount += hasPending != 0;
    }

    if (manager->usedSlotCount && !manager->jobId && !manager->isPaused)
    {
        manager->lastPollSeconds = nowSeconds;
        xferUpdateFirst(manager, db, scratch, remotes, remoteCount);
    }

    b32 hasUpload = xferHasUpload(manager);
    TransferUpdateResult result =
    {
        .isActive = manager->jobId || (manager->usedSlotCount && !manager->isPaused),
        .didUploadsFinish = manager->hasUploadSucceeded && !hasUpload,
    };
    manager->hasUploadSucceeded &= !result.didUploadsFinish;
    return result;
}

// NOTE: Marked in the file first: a crash before the copy stopped doesn't bring it back.
static void xferCancelRunning(TransferManager* manager, TransferDb* db, MemoryStack* scratch)
{
    if (!manager->isCanceling)
    {
        manager->isCanceling = 1;
        TransferRecord* running = xferGetSlot(manager, 0);
        tdbCancelPending(db, running);
        remoteStopJob(scratch, manager->jobId);
    }
}

void xferCancel(TransferManager* manager, TransferDb* db, MemoryStack* scratch, u32 index)
{
    Assert(index < manager->usedSlotCount);
    if (!index && manager->jobId)
    {
        xferCancelRunning(manager, db, scratch);
        return;
    }

    TransferRecord* canceled = xferGetSlot(manager, index);
    tdbCancelPending(db, canceled);

    for (u32 i = index; i + 1 < manager->usedSlotCount; i += 1)
    {
        TransferRecord* slot = xferGetSlot(manager, i);
        const TransferRecord* nextSlot = xferGetSlot(manager, i + 1);
        *slot = *nextSlot;
    }
    manager->usedSlotCount -= 1;
}

void xferCancelAll(TransferManager* manager, TransferDb* db, MemoryStack* scratch)
{
    u32 runningCount = 0;
    if (manager->jobId)
    {
        xferCancelRunning(manager, db, scratch);
        runningCount = 1;
    }

    tdbClearPending(db);
    manager->usedSlotCount = runningCount;
}

void xferPause(TransferManager* manager, MemoryStack* scratch)
{
    manager->isPaused = 1;
    if (manager->jobId && !manager->isCanceling && !manager->isStoppingForPause)
    {
        manager->isStoppingForPause = 1;
        remoteStopJob(scratch, manager->jobId);
    }
}

void xferResume(TransferManager* manager)
{
    manager->isPaused = 0;
}

#undef MM_SCOPE_NAME
