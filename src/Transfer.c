#define MM_SCOPE_NAME "Transfer"

#include "Transfer.h"
#include "Rclone.h"
#include "Utf8.h"
#include "Strings.h"

#include <string.h>

static Str32 xferGetRemotePath(TransferItem* active)
{
    Str32 path =
    {
        .data = active->text,
        .size = active->remotePathLength,
    };
    return path;
}

static Str32 xferGetLocalPath(TransferItem* active)
{
    Str32 path =
    {
        .data = active->text + active->remotePathLength,
        .size = active->localPathLength,
    };
    return path;
}

struct TransferSlot
{
    TransferRow row;
    u32 remote[XFER_REMOTE_LENGTH];
    u32 local[XFER_LOCAL_LENGTH];
};

static Str32 xferCopyText(u32* buffer, uptr capacity, Str32 text)
{
    Str32 result =
    {
        .data = buffer,
        .size = text.size < capacity ? text.size : capacity,
    };
    if (result.size)
    {
        memcpy(buffer, text.data, result.size * sizeof(u32));
    }
    return result;
}

static void xferPushHistory(TransferRing* history, TransferRow row, TransferDbId id)
{
    u32 index = history->nextSlot;
    TransferSlot* slot = &history->slots[index];
    if (history->entryCount == history->capacity)
    {
        history->size -= slot->row.size;
        history->bytesDone -= slot->row.bytesDone;
    }
    else
    {
        history->entryCount += 1;
    }

    row.remotePath = xferCopyText(slot->remote, ArrayCount(slot->remote), row.remotePath);
    row.localPath = xferCopyText(slot->local, ArrayCount(slot->local), row.localPath);
    if (history->errors)
    {
        row.error = xferCopyText(history->errors[index], XFER_ERROR_LENGTH, row.error);
    }
    row.dbId = id;
    slot->row = row;
    history->size += row.size;
    history->bytesDone += row.bytesDone;
    history->nextSlot = (index + 1) % history->capacity;
    u32 first = history->entryCount == history->capacity ? history->nextSlot : 0;
    history->firstRecordId = history->slots[first].row.dbId;
}

TransferRow xferGetHistoryRow(TransferRing* history, u32 index)
{
    Assert(index < history->entryCount);
    u32 slot = (history->nextSlot + history->capacity - 1 - index) % history->capacity;
    return history->slots[slot].row;
}

static void xferRecord(TransferManager* queue, TransferRow row)
{
    b32 isDone = row.state == TransferState_Done;
    TransferRing* history = isDone ? &queue->done : &queue->failed;
    TransferDbId id = {0};
    if (!history->hasFileError)
    {
        if (isDone)
        {
            id = tdbAppendDone(&queue->db, queue->scratch.first, &row);
        }
        else
        {
            id = tdbAppendFailed(&queue->db, queue->scratch.first, &row);
        }
        history->hasFileError = !id.value;
    }
    xferPushHistory(history, row, id);
}

static void xferFinish(TransferManager* queue, TransferRow row)
{
    xferRecord(queue, row);
    TransferRing* history = row.state == TransferState_Done ? &queue->done : &queue->failed;
    if (history->hasFileError || !tdbSetState(&queue->db, row.dbId, row.state))
    {
        queue->hasPendingFileError = 1;
    }
}

static void xferResetHistory(TransferRing* history)
{
    history->entryCount = 0;
    history->nextSlot = 0;
    history->firstRecordId.value = 0;
    history->wasClearedAsCorrupt = 0;
    history->size = 0;
    history->bytesDone = 0;
}

static b32 xferLoadHistory(TransferManager* queue, TransferRing* history, uptr chunkSize)
{
    xferResetHistory(history);
    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "history window");
    b32 isDone = history == &queue->done;
    TransferReader reader = {0};
    b32 ok = isDone ? tdbBeginDoneRead(&queue->db, &reader, scratch, history->capacity, chunkSize) :
        tdbBeginFailedRead(&queue->db, &reader, scratch, history->capacity, chunkSize);
    if (reader.exceedsLimit)
    {
        ok = isDone ? tdbClearDone(&queue->db) : tdbClearFailed(&queue->db);
        history->wasClearedAsCorrupt = ok;
    }
    else if (ok)
    {
        while (tdbNextLine(&reader))
        {
            MemoryStackMark lineMark = mmStackGetMarkNamed(scratch, "history text");
            TransferRow row = {0};
            b32 valid = isDone ? tdbReadDone(&reader, &row) : tdbReadFailed(&reader, &row);
            if (valid)
            {
                row.transferId = queue->nextTransferId++;
                xferPushHistory(history, row, reader.id);
            }
            mmStackRewind(scratch, lineMark);
        }
        ok = tdbEndRead(&reader);
        if (!ok)
        {
            xferResetHistory(history);
        }
    }
    mmStackRewind(scratch, mark);
    return ok;
}

static b32 xferCreateHistory(TransferManager* queue, TransferRing* history, MemoryStack* permanent, u32 capacity)
{
    history->capacity = capacity;
    history->slots = mmStackPush(permanent, sizeof(TransferSlot) * capacity);
    history->errors = 0;
    if (history == &queue->failed)
    {
        history->errors = mmStackPush(permanent, sizeof(*history->errors) * capacity);
        if (!history->errors)
        {
            return 0;
        }
    }
    if (!history->slots)
    {
        return 0;
    }
    history->hasFileError = !xferLoadHistory(queue, history, Kilobytes(64));
    return 1;
}

static void xferResetPending(PendingTransfers* pending)
{
    pending->entryCount = 0;
    pending->visibleCount = 0;
    pending->size = 0;
    pending->uploadCount = 0;
}

b32 xferCreate(TransferManager* queue, Scratch scratch, MemoryStack* permanent, Str8 directory, b32 isScript)
{
    if (!tdbOpen(&queue->db, scratch.first, directory, isScript))
    {
        return 0;
    }

    queue->scratch = scratch;
    queue->hasPendingFileError = 0;
    queue->lastPollTime = 0.0;
    queue->hasUploadSucceeded = 0;
    queue->runningCount = 0;
    queue->nextTransferId = 0;

    mmStackGetMarkNamed(permanent, "pending slots");
    TransferItem* items = mmStackPush(permanent, sizeof(TransferItem) * XFER_PENDING_SLOT_COUNT);
    if (!items)
    {
        return 0;
    }
    xferResetPending(&queue->pending);
    for (u32 i = 0; i < XFER_PENDING_SLOT_COUNT; i += 1)
    {
        queue->pending.slots[i] = &items[i];
    }
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
    {
        queue->active[i].isUsed = 0;
    }
    mmStackGetMarkNamed(permanent, "history slots");
    return xferCreateHistory(queue, &queue->done, permanent, XFER_DONE_SLOT_COUNT) &&
        xferCreateHistory(queue, &queue->failed, permanent, XFER_FAILED_SLOT_COUNT);
}

static void xferShowPending(TransferManager* queue, TransferRow row)
{
    PendingTransfers* pending = &queue->pending;
    TransferItem* item = pending->slots[pending->visibleCount];
    pending->visibleCount += 1;
    item->dbId = row.dbId;
    item->direction = row.direction;
    item->size = row.size;
    item->transferId = queue->nextTransferId++;
    item->remotePathLength = (u32)row.remotePath.size;
    item->localPathLength = (u32)row.localPath.size;
    memcpy(item->text, row.remotePath.data, row.remotePath.size * sizeof(u32));
    memcpy(item->text + row.remotePath.size, row.localPath.data, row.localPath.size * sizeof(u32));
}

static void xferEnqueue(TransferManager* queue, TransferRow row)
{
    PendingTransfers* pending = &queue->pending;
    if (pending->visibleCount < XFER_PENDING_SLOT_COUNT)
    {
        xferShowPending(queue, row);
    }
    else if (pending->entryCount == pending->visibleCount)
    {
        pending->nextRecord = row.dbId;
    }
    pending->entryCount += 1;
    pending->uploadCount += row.direction == TransferDirection_Upload;
    pending->size += row.size;
}

static void xferRemovePending(TransferManager* queue, u32 index)
{
    PendingTransfers* pending = &queue->pending;
    TransferItem* item = pending->slots[index];
    pending->entryCount -= 1;
    pending->uploadCount -= item->direction == TransferDirection_Upload;
    pending->size -= item->size;

    // NOTE: Move pointers only. Reuse the freed slot at the tail.
    pending->visibleCount -= 1;
    uptr count = pending->visibleCount - index;
    memmove(pending->slots + index, pending->slots + index + 1, count * sizeof(*pending->slots));
    pending->slots[pending->visibleCount] = item;

    if (pending->visibleCount < pending->entryCount)
    {
        MemoryStack* scratch = queue->scratch.first;
        MemoryStackMark mark = mmStackGetMarkNamed(scratch, "pending refill");
        TransferRow row;
        if (tdbReadNextPending(&queue->db, scratch, &pending->nextRecord, &row))
        {
            xferShowPending(queue, row);
        }
        else
        {
            queue->hasPendingFileError = 1;
        }
        mmStackRewind(scratch, mark);
    }
}

b32 xferAdd(TransferManager* queue, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size)
{
    if (queue->hasPendingFileError || !queue->remoteName.size || !remotePath.size || !localPath.size ||
        remotePath.size + localPath.size > XFER_MAX_TEXT_LENGTH)
    {
        return 0;
    }

    TransferRow row =
    {
        .direction = direction,
        .remotePath = remotePath,
        .localPath = localPath,
        .size = size,
    };

    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "pending line");
    PendingMetadata metadata =
    {
        .remoteName = queue->remoteName,
    };
    if (direction == TransferDirection_Upload)
    {
        SysFileInfo info = sysGetFileInfo(scratch, utf8FromStr32(scratch, localPath));
        metadata.modifiedTime = info.modifiedTime;
    }
    row.dbId = tdbAppendPending(&queue->db, scratch, &row, metadata);
    mmStackRewind(scratch, mark);
    if (!row.dbId.value)
    {
        queue->hasPendingFileError = 1;
        return 0;
    }
    xferEnqueue(queue, row);
    return 1;
}

static b32 xferRestoreEntry(TransferManager* queue, TransferRow row, PendingMetadata metadata,
    Str32* names, u32 nameCount, u32* selected)
{
    u32 index = 0;
    while (index < nameCount && !str32Equals(names[index], metadata.remoteName))
    {
        index += 1;
    }
    if (index == nameCount)
    {
        row.error = Str32Lit("Remote missing");
    }
    else if (row.direction == TransferDirection_Upload)
    {
        MemoryStack* scratch = queue->scratch.first;
        Str8 path = utf8FromStr32(scratch, row.localPath);
        if (!path.data)
        {
            return 0;
        }
        SysFileInfo info = sysGetFileInfo(scratch, path);
        if (!info.doesExist || info.size != row.size || info.modifiedTime != metadata.modifiedTime)
        {
            row.error = Str32Lit("Source changed");
        }
    }

    if (row.error.size)
    {
        row.state = TransferState_Failed;
        row.bytesDone = 0;
        row.transferId = queue->nextTransferId++;
        xferFinish(queue, row);
        return !queue->hasPendingFileError;
    }

    if (queue->pending.entryCount && index != *selected)
    {
        return 0;
    }
    *selected = index;
    xferEnqueue(queue, row);
    return 1;
}

b32 xferLoadPending(TransferManager* queue, Str32* names, u32 nameCount, u32* selected)
{
    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "pending scan");
    TransferReader reader = {0};
    b32 ok = tdbBeginPendingRead(&queue->db, &reader, scratch);
    while (ok && tdbNextLine(&reader))
    {
        MemoryStackMark lineMark = mmStackGetMarkNamed(scratch, "pending entry");
        TransferRow row = {0};
        PendingMetadata metadata;
        if (tdbReadPending(&reader, &row, &metadata))
        {
            ok = xferRestoreEntry(queue, row, metadata, names, nameCount, selected);
        }
        mmStackRewind(scratch, lineMark);
    }
    ok = ok && tdbEndPendingRead(&reader, queue->pending.entryCount != 0);
    mmStackRewind(scratch, mark);
    return ok;
}

// NOTE: A finished job moves its transfer to done or failed, with rclone's error copied into the entry.
static void xferFinishJobCall(TransferManager* queue, TransferItem* active, RcloneCopyJob* job)
{
    if (!job->finished)
    {
        active->jobId = job->id;
        active->bytesDone = job->bytesDone < active->size ? job->bytesDone : active->size;
        return;
    }

    b32 hasFailed = job->error.size != 0;
    TransferRow row =
    {
        .dbId = active->dbId,
        .direction = active->direction,
        .state = hasFailed ? TransferState_Failed : TransferState_Done,
        .size = active->size,
        .bytesDone = hasFailed ? active->bytesDone : active->size,
        .transferId = active->transferId,
        .remotePath = xferGetRemotePath(active),
        .localPath = xferGetLocalPath(active),
        .error = job->error,
    };
    xferFinish(queue, row);
    active->isUsed = 0;
    queue->runningCount -= 1;
    queue->hasUploadSucceeded |= !hasFailed && row.direction == TransferDirection_Upload;
}

// NOTE: Moves the head of pending into a free slot and starts its job.
static void xferStartNext(TransferManager* queue, const RemoteConnection* connection)
{
    TransferItem* active = 0;
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT && !active; i += 1)
    {
        active = queue->active[i].isUsed ? 0 : &queue->active[i];
    }
    Assert(active);

    TransferItem* entry = queue->pending.slots[0];
    active->dbId = entry->dbId;
    active->isUsed = 1;
    active->direction = entry->direction;
    active->size = entry->size;
    active->bytesDone = 0;
    active->jobId = 0;
    active->remotePathLength = entry->remotePathLength;
    active->localPathLength = entry->localPathLength;
    active->transferId = entry->transferId;
    memcpy(active->text, entry->text, (entry->remotePathLength + entry->localPathLength) * sizeof(u32));
    xferRemovePending(queue, 0);
    queue->runningCount += 1;

    RcloneS3Remote s3 =
    {
        .endpoint = connection->endpoint,
        .region = connection->region,
        .accessKeyId = connection->accessKeyId,
        .secretAccessKey = connection->secret,
    };
    RcloneCopyJob job = {0};
    MemoryStackMark errorMark = mmStackGetMark(queue->scratch.second);
    Str32 remotePath = xferGetRemotePath(active);
    Str32 localPath = xferGetLocalPath(active);
    if (active->direction == TransferDirection_Download)
    {
        rcDownloadStart(queue->scratch.first, queue->scratch.second, &s3, remotePath, localPath, &job);
    }
    else
    {
        rcUploadStart(queue->scratch.first, queue->scratch.second, &s3, localPath, remotePath, &job);
    }
    xferFinishJobCall(queue, active, &job);
    mmStackRewind(queue->scratch.second, errorMark);
}

TransferUpdateResult xferUpdate(TransferManager* queue, const RemoteConnection* connection, f64 now)
{
    TransferUpdateResult result = {0};
    if (now - queue->lastPollTime >= XFER_POLL_INTERVAL)
    {
        queue->lastPollTime = now;
        for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
        {
            TransferItem* active = &queue->active[i];
            if (active->isUsed)
            {
                RcloneCopyJob job =
                {
                    .id = active->jobId,
                };
                MemoryStackMark errorMark = mmStackGetMark(queue->scratch.second);
                rcCopyPoll(queue->scratch.first, queue->scratch.second, &job);
                xferFinishJobCall(queue, active, &job);
                mmStackRewind(queue->scratch.second, errorMark);
            }
        }
    }

    while (queue->runningCount < XFER_MAX_RUNNING_COUNT && queue->pending.visibleCount)
    {
        xferStartNext(queue, connection);
    }

    b32 isUploadActive = queue->pending.uploadCount != 0;
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
    {
        isUploadActive |= queue->active[i].isUsed && queue->active[i].direction == TransferDirection_Upload;
    }
    result.isActive = queue->runningCount || queue->pending.visibleCount;
    result.didUploadsFinish = queue->hasUploadSucceeded && !isUploadActive;
    queue->hasUploadSucceeded &= isUploadActive;
    return result;
}

void xferGetBytes(TransferManager* queue, uptr* bytesDone, uptr* size)
{
    *bytesDone = queue->failed.bytesDone + queue->done.bytesDone;
    *size = queue->pending.size + queue->failed.size + queue->done.size;
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
    {
        if (queue->active[i].isUsed)
        {
            *bytesDone += queue->active[i].bytesDone;
            *size += queue->active[i].size;
        }
    }
}

u32 xferGetRowCount(TransferManager* queue)
{
    return queue->runningCount + queue->pending.visibleCount;
}

TransferRow xferGetRow(TransferManager* queue, u32 index)
{
    Assert(index < xferGetRowCount(queue));
    TransferRow row = {0};
    TransferItem* item;
    if (index < queue->runningCount)
    {
        u32 slot = 0;
        while (!queue->active[slot].isUsed || index)
        {
            index -= queue->active[slot].isUsed;
            slot += 1;
        }
        item = &queue->active[slot];
        row.state = TransferState_Running;
        row.activeIndex = slot;
        row.bytesDone = item->bytesDone;
    }
    else
    {
        row.pendingIndex = index - queue->runningCount;
        item = queue->pending.slots[row.pendingIndex];
        row.state = TransferState_Queued;
    }

    row.direction = item->direction;
    row.remotePath = xferGetRemotePath(item);
    row.localPath = xferGetLocalPath(item);
    row.size = item->size;
    row.dbId = item->dbId;
    row.transferId = item->transferId;
    return row;
}

void xferCancel(TransferManager* queue, const TransferRow* row)
{
    if (row->state != TransferState_Running && row->state != TransferState_Queued)
    {
        return;
    }
    TransferRow canceled = *row;
    canceled.state = TransferState_Canceled;
    if (row->state == TransferState_Running)
    {
        TransferItem* active = &queue->active[row->activeIndex];
        rcJobStop(queue->scratch.first, active->jobId);
        active->isUsed = 0;
        queue->runningCount -= 1;
    }
    xferFinish(queue, canceled);
    if (row->state == TransferState_Queued)
    {
        xferRemovePending(queue, row->pendingIndex);
    }
}

void xferCancelAll(TransferManager* queue)
{
    // NOTE: Removing the head refills the window until the whole file is drained.
    while (xferGetRowCount(queue))
    {
        TransferRow row = xferGetRow(queue, 0);
        xferCancel(queue, &row);
    }
}

void xferClearFinished(TransferManager* queue)
{
    TransferRing* histories[] = {&queue->done, &queue->failed};
    for (u32 i = 0; i < ArrayCount(histories); i += 1)
    {
        TransferRing* history = histories[i];
        b32 ok = history == &queue->done ? tdbClearDone(&queue->db) : tdbClearFailed(&queue->db);
        history->hasFileError = !ok;
        if (!history->hasFileError)
        {
            xferResetHistory(history);
        }
    }
}

#undef MM_SCOPE_NAME
