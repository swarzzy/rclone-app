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

static const TransferRemote* xferFindRemote(const TransferRemote* remotes, u32 remoteCount, Str32 name)
{
    for (u32 i = 0; i < remoteCount; i += 1)
    {
        if (str32Equals(remotes[i].name, name))
        {
            return &remotes[i];
        }
    }
    return 0;
}

// NOTE: Keeps a running job's id. A finished one retires the first slot to done, or to failed with its error logged.
static void xferTakeJobReply(TransferManager* manager, TransferDb* db, MemoryStack* scratch, const RcloneCopyJob* job)
{
    if (!job->finished)
    {
        manager->jobId = job->id;
        return;
    }

    TransferRecord* record = xferGetSlot(manager, 0);
    if (job->error.size)
    {
        MemoryStackMark mark = mmStackGetMarkNamed(scratch, "transfer error");
        Str8 remotePath = tdbGetRemotePath(record);
        Str8 error = utf8FromStr32(scratch, job->error);
        LogError("transfer of %.*s failed: %.*s", (int)remotePath.size, (char*)remotePath.data, (int)error.size, (char*)error.data);
        mmStackRewind(scratch, mark);
        tdbAppendFailed(db, scratch, record);
    }
    else
    {
        tdbAppendDone(db, scratch, record);
        manager->hasUploadSucceeded |= record->direction == TransferDirection_Upload;
    }
    manager->jobId = 0;
    manager->firstSlot = (manager->firstSlot + 1) % XFER_SLOT_COUNT;
    manager->usedSlotCount -= 1;
}

static void xferStartFirst(TransferManager* manager, TransferDb* db, Scratch scratch, const TransferRemote* remotes, u32 remoteCount)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch.first, "transfer start");
    MemoryStackMark errorMark = mmStackGetMarkNamed(scratch.second, "transfer error");
    const TransferRecord* record = xferGetSlot(manager, 0);
    Str32 remotePath = utf8ToStr32(scratch.first, tdbGetRemotePath(record));
    Str32 localPath = utf8ToStr32(scratch.first, tdbGetLocalPath(record));
    const TransferRemote* remote = xferFindRemote(remotes, remoteCount, utf8ToStr32(scratch.first, tdbGetRemoteName(record)));
    RcloneCopyJob job = {0};
    if (remote)
    {
        RcloneS3Remote s3 =
        {
            .endpoint = remote->connection.endpoint,
            .region = remote->connection.region,
            .accessKeyId = remote->connection.accessKeyId,
            .secretAccessKey = remote->connection.secret,
        };
        if (record->direction == TransferDirection_Upload)
        {
            rcUploadStart(scratch.first, scratch.second, &s3, localPath, remotePath, &job);
        }
        else
        {
            rcDownloadStart(scratch.first, scratch.second, &s3, remotePath, localPath, &job);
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

#undef MM_SCOPE_NAME
