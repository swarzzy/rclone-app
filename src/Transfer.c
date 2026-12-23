#define MM_SCOPE_NAME "Transfer"

#include "Transfer.h"
#include "Rclone.h"
#include "Utf8.h"
#include "Strings.h"

#include <string.h>

b32 xferDoPathsFit(Str32 remotePath, Str32 localPath)
{
    return utf8GetEncodedSize(remotePath) + utf8GetEncodedSize(localPath) <= XFER_MAX_PATHS_SIZE;
}

// NOTE: Stops before the first character that doesn't fit. Returns the bytes written.
static u32 xferEncodeText(u8* buffer, uptr capacity, Str32 text)
{
    uptr size = 0;
    for (uptr i = 0; i < text.size; i += 1)
    {
        u8 bytes[UTF8_MAX_BYTES];
        u32 count = utf8Encode(text.data[i], bytes);
        if (size + count > capacity)
        {
            break;
        }
        memcpy(buffer + size, bytes, count);
        size += count;
    }
    return (u32)size;
}

// NOTE: Only history loaded from disk can have paths over the limit: they are cut, the local one first.
static void xferWriteRecord(TransferRecord* record, const TransferRow* row)
{
    record->dbId = row->dbId;
    record->size = row->size;
    record->bytesDone = row->bytesDone;
    record->jobId = 0;
    record->isUsed = 0;
    record->state = row->state;
    record->direction = row->direction;
    record->transferId = row->transferId;

    record->remotePathSize = xferEncodeText(record->text, XFER_MAX_PATHS_SIZE, row->remotePath);
    u8* localPath = record->text + record->remotePathSize;
    record->localPathSize = xferEncodeText(localPath, XFER_MAX_PATHS_SIZE - record->remotePathSize, row->localPath);
    uptr pathsSize = record->remotePathSize + record->localPathSize;
    record->errorSize = xferEncodeText(record->text + pathsSize, XFER_RECORD_TEXT_SIZE - pathsSize, row->error);
}

static TransferRow xferReadRecord(TransferRecord* record, MemoryStack* stack)
{
    Str8 remotePath =
    {
        .data = record->text,
        .size = record->remotePathSize,
    };
    Str8 localPath =
    {
        .data = remotePath.data + remotePath.size,
        .size = record->localPathSize,
    };
    Str8 error =
    {
        .data = localPath.data + localPath.size,
        .size = record->errorSize,
    };
    TransferRow row =
    {
        .state = record->state,
        .direction = record->direction,
        .remotePath = utf8ToStr32(stack, remotePath),
        .localPath = utf8ToStr32(stack, localPath),
        .error = utf8ToStr32(stack, error),
        .size = record->size,
        .bytesDone = record->bytesDone,
        .transferId = record->transferId,
        .dbId = record->dbId,
    };
    return row;
}

static void xferPushHistory(TransferRing* history, TransferRow row, TransferDbId id)
{
    u32 index = history->nextSlot;
    TransferRecord* slot = &history->slots[index];
    if (history->entryCount == history->capacity)
    {
        history->size -= slot->size;
        history->bytesDone -= slot->bytesDone;
    }
    else
    {
        history->entryCount += 1;
    }

    row.dbId = id;
    xferWriteRecord(slot, &row);
    history->size += row.size;
    history->bytesDone += row.bytesDone;
    history->nextSlot = (index + 1) % history->capacity;
    u32 first = history->entryCount == history->capacity ? history->nextSlot : 0;
    history->firstRecordId = history->slots[first].dbId;
}

TransferRow xferGetHistoryRow(TransferRing* history, u32 index, MemoryStack* stack)
{
    Assert(index < history->entryCount);
    u32 slot = (history->nextSlot + history->capacity - 1 - index) % history->capacity;
    return xferReadRecord(&history->slots[slot], stack);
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
    history->slots = mmStackPush(permanent, sizeof(TransferRecord) * capacity);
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
    TransferRecord* records = mmStackPush(permanent, sizeof(TransferRecord) * XFER_PENDING_SLOT_COUNT);
    if (!records)
    {
        return 0;
    }
    xferResetPending(&queue->pending);
    for (u32 i = 0; i < XFER_PENDING_SLOT_COUNT; i += 1)
    {
        queue->pending.slots[i] = &records[i];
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
    row.transferId = queue->nextTransferId++;
    xferWriteRecord(pending->slots[pending->visibleCount], &row);
    pending->visibleCount += 1;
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
    TransferRecord* record = pending->slots[index];
    pending->entryCount -= 1;
    pending->uploadCount -= record->direction == TransferDirection_Upload;
    pending->size -= record->size;

    // NOTE: Move pointers only. Reuse the freed slot at the tail.
    pending->visibleCount -= 1;
    uptr count = pending->visibleCount - index;
    memmove(pending->slots + index, pending->slots + index + 1, count * sizeof(*pending->slots));
    pending->slots[pending->visibleCount] = record;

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
        !xferDoPathsFit(remotePath, localPath))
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

// NOTE: A finished job moves its transfer to done or failed, with rclone's error copied into the record.
static void xferFinishJobCall(TransferManager* queue, TransferRecord* active, RcloneCopyJob* job)
{
    if (!job->finished)
    {
        active->jobId = job->id;
        active->bytesDone = job->bytesDone < active->size ? job->bytesDone : active->size;
        return;
    }

    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "finished transfer");
    b32 hasFailed = job->error.size != 0;
    TransferRow row = xferReadRecord(active, scratch);
    row.state = hasFailed ? TransferState_Failed : TransferState_Done;
    row.bytesDone = hasFailed ? active->bytesDone : active->size;
    row.error = job->error;
    xferFinish(queue, row);
    mmStackRewind(scratch, mark);
    active->isUsed = 0;
    queue->runningCount -= 1;
    queue->hasUploadSucceeded |= !hasFailed && row.direction == TransferDirection_Upload;
}

// NOTE: Moves the head of pending into a free slot and starts its job.
static void xferStartNext(TransferManager* queue, const RemoteConnection* connection)
{
    TransferRecord* active = 0;
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT && !active; i += 1)
    {
        active = queue->active[i].isUsed ? 0 : &queue->active[i];
    }
    Assert(active);

    *active = *queue->pending.slots[0];
    active->isUsed = 1;
    active->state = TransferState_Running;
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
    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "started transfer");
    MemoryStackMark errorMark = mmStackGetMark(queue->scratch.second);
    TransferRow row = xferReadRecord(active, scratch);
    if (active->direction == TransferDirection_Download)
    {
        rcDownloadStart(scratch, queue->scratch.second, &s3, row.remotePath, row.localPath, &job);
    }
    else
    {
        rcUploadStart(scratch, queue->scratch.second, &s3, row.localPath, row.remotePath, &job);
    }
    xferFinishJobCall(queue, active, &job);
    mmStackRewind(queue->scratch.second, errorMark);
    mmStackRewind(scratch, mark);
}

TransferUpdateResult xferUpdate(TransferManager* queue, const RemoteConnection* connection, f64 now)
{
    TransferUpdateResult result = {0};
    if (now - queue->lastPollTime >= XFER_POLL_INTERVAL)
    {
        queue->lastPollTime = now;
        for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
        {
            TransferRecord* active = &queue->active[i];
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

TransferRow xferGetRow(TransferManager* queue, u32 index, MemoryStack* stack)
{
    Assert(index < xferGetRowCount(queue));
    TransferRow row;
    if (index < queue->runningCount)
    {
        u32 slot = 0;
        while (!queue->active[slot].isUsed || index)
        {
            index -= queue->active[slot].isUsed;
            slot += 1;
        }
        row = xferReadRecord(&queue->active[slot], stack);
        row.activeIndex = slot;
    }
    else
    {
        u32 pendingIndex = index - queue->runningCount;
        row = xferReadRecord(queue->pending.slots[pendingIndex], stack);
        row.pendingIndex = pendingIndex;
    }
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
        TransferRecord* active = &queue->active[row->activeIndex];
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
    MemoryStack* scratch = queue->scratch.first;
    while (xferGetRowCount(queue))
    {
        MemoryStackMark mark = mmStackGetMarkNamed(scratch, "canceled transfer");
        TransferRow row = xferGetRow(queue, 0, scratch);
        xferCancel(queue, &row);
        mmStackRewind(scratch, mark);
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
