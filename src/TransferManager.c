#define MM_SCOPE_NAME "TransferManager"

#include "TransferManager.h"
#include "Rclone.h"
#include "Strings.h"
#include "Utf8.h"

// NOTE: index counts from the running transfer.
static TransferRecord* xferGetSlot(TransferManager* manager, u32 index)
{
    Assert(index < XFER_SLOT_COUNT);
    return &manager->slots[(manager->firstSlot + index) % XFER_SLOT_COUNT];
}

b32 xferFindS3Remote(const TransferRemote* remotes, u32 remoteCount, Str32 name, RcloneS3Remote* s3)
{
    for (u32 i = 0; i < remoteCount; i += 1)
    {
        if (str32Equals(remotes[i].name, name))
        {
            const RemoteConnection* connection = &remotes[i].connection;
            s3->endpoint = connection->endpoint;
            s3->region = connection->region;
            s3->accessKeyId = connection->accessKeyId;
            s3->secretAccessKey = connection->secret;
            return 1;
        }
    }
    return 0;
}

// NOTE: Keeps a running job's id and progress. A finished one retires the first slot to done, or to failed with its
// error logged. One that was canceled and stopped just leaves.
static void xferTakeJobReply(TransferManager* manager, TransferDb* db, MemoryStack* scratch, const RcloneCopyJob* job)
{
    TransferRecord* record = xferGetSlot(manager, 0);
    if (!job->finished)
    {
        manager->jobId = job->id;
        manager->bytesDone = job->bytesDone < record->size ? job->bytesDone : record->size;
        manager->bytesPerSecond = job->bytesPerSecond;
        return;
    }

    if (!job->error.size)
    {
        tdbAppendDone(db, scratch, record);
        manager->hasUploadSucceeded |= record->direction == TransferDirection_Upload;
    }
    else if (!manager->isCanceling)
    {
        MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer error");
        Str8 remotePath = tdbGetRemotePath(record);
        Str8 error = utf8FromStr32(scratch, job->error);
        LogError("transfer of %.*s failed: %.*s", (int)remotePath.size, (char*)remotePath.data, (int)error.size, (char*)error.data);
        mmStackRewind(scratch, mark);
        tdbAppendFailed(db, scratch, record, job->error);
    }
    manager->jobId = 0;
    manager->isCanceling = 0;
    manager->firstSlot = (manager->firstSlot + 1) % XFER_SLOT_COUNT;
    manager->usedSlotCount -= 1;
}

static void xferStartFirst(TransferManager* manager, TransferDb* db, Scratch scratch, const TransferRemote* remotes, u32 remoteCount)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch.first, "transfer start");
    MemoryStackMark errorMark = mmStackGetMarkNamed(scratch.second, "transfer error");
    const TransferRecord* record = xferGetSlot(manager, 0);
    Str8 remotePathUtf8 = tdbGetRemotePath(record);
    Str8 localPathUtf8 = tdbGetLocalPath(record);
    Str8 remoteNameUtf8 = tdbGetRemoteName(record);
    Str32 remotePath = utf8ToStr32(scratch.first, remotePathUtf8);
    Str32 localPath = utf8ToStr32(scratch.first, localPathUtf8);
    Str32 remoteName = utf8ToStr32(scratch.first, remoteNameUtf8);
    RcloneS3Remote s3 = {0};
    RcloneCopyJob job = {0};
    b32 isRemoteFound = xferFindS3Remote(remotes, remoteCount, remoteName, &s3);
    if (isRemoteFound)
    {
        if (record->direction == TransferDirection_Upload)
        {
            rcUploadStart(scratch.first, scratch.second, &s3, localPath, remotePath, record->existing, &job);
        }
        else
        {
            rcDownloadStart(scratch.first, scratch.second, &s3, remotePath, localPath, record->existing, &job);
        }
    }
    else
    {
        job.finished = 1;
        job.error = Str32Lit("its remote was removed or renamed");
    }
    xferTakeJobReply(manager, db, scratch.first, &job);
    mmStackRewind(scratch.second, errorMark);
    mmStackRewind(scratch.first, mark);
}

static void xferPollFirst(TransferManager* manager, TransferDb* db, Scratch scratch)
{
    MemoryStackMark errorMark = mmStackGetMarkNamed(scratch.second, "transfer error");
    RcloneCopyJob job =
    {
        .id = manager->jobId,
    };
    rcCopyPoll(scratch.first, scratch.second, &job);
    xferTakeJobReply(manager, db, scratch.first, &job);
    mmStackRewind(scratch.second, errorMark);
}

static b32 xferHasUpload(TransferManager* manager)
{
    for (u32 i = 0; i < manager->usedSlotCount; i += 1)
    {
        if (xferGetSlot(manager, i)->direction == TransferDirection_Upload)
        {
            return 1;
        }
    }
    return 0;
}

TransferUpdateResult xferUpdate(TransferManager* manager, TransferDb* db, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, f64 now)
{
    if (manager->jobId && now - manager->lastPollTime >= XFER_POLL_INTERVAL)
    {
        manager->lastPollTime = now;
        xferPollFirst(manager, db, scratch);
    }

    while (manager->usedSlotCount < XFER_SLOT_COUNT && tdbReadNextPending(db, scratch.first, xferGetSlot(manager, manager->usedSlotCount)))
    {
        manager->usedSlotCount += 1;
    }

    if (manager->usedSlotCount && !manager->jobId)
    {
        manager->lastPollTime = now;
        xferStartFirst(manager, db, scratch, remotes, remoteCount);
    }

    TransferUpdateResult result =
    {
        .isActive = manager->usedSlotCount != 0,
        .didUploadsFinish = manager->hasUploadSucceeded && !xferHasUpload(manager),
    };
    manager->hasUploadSucceeded &= !result.didUploadsFinish;
    return result;
}

// NOTE: Marked in the file first: a crash before rclone stopped doesn't bring it back.
static void xferCancelRunning(TransferManager* manager, TransferDb* db, MemoryStack* scratch)
{
    if (!manager->isCanceling)
    {
        manager->isCanceling = 1;
        tdbCancelPending(db, xferGetSlot(manager, 0));
        rcJobStop(scratch, manager->jobId);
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

    tdbCancelPending(db, xferGetSlot(manager, index));
    for (u32 i = index; i + 1 < manager->usedSlotCount; i += 1)
    {
        *xferGetSlot(manager, i) = *xferGetSlot(manager, i + 1);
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

#undef MM_SCOPE_NAME
