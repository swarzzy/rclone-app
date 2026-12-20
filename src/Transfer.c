#define MM_SCOPE_NAME "Transfer"

#include "Transfer.h"
#include "Rclone.h"
#include "Utf8.h"
#include "Strings.h"

#include <string.h>

// NOTE: A chain entry: this header, then the remote path, the local path, as u32 characters.
struct TransferEntry
{
    uptr lineOffset;
    uptr entrySize; // NOTE: Bytes, header and texts, rounded up to 8.
    TransferDirection direction;
    b32 isRemoved; // NOTE: A hole: the transfer moved to another collection.
    uptr size; // NOTE: Bytes to copy, as known when added.
    u32 remotePathLength;
    u32 localPathLength;
    u32 transferId;
};

// NOTE: The start of every chain block. Entries follow, 8-byte aligned.
typedef struct TransferBlock
{
    u8* nextBlock;
    uptr usedSize; // NOTE: Bytes, this header included.
    uptr liveCount; // NOTE: Entries that aren't holes.
} TransferBlock;

static u32* xferGetEntryText(TransferEntry* entry)
{
    return (u32*)(entry + 1);
}

static void xferCreateChain(TransferChain* chain)
{
    TransferChain empty = {0};
    *chain = empty;
}

// NOTE: Links a fresh block at the end of the chain. 0 when the allocator has none left.
static TransferBlock* xferPushBlock(TransferManager* queue, TransferChain* chain)
{
    TransferBlock* block = mmBlockAlloc(queue->blocks);
    if (!block)
    {
        return 0;
    }

    TransferBlock empty =
    {
        .usedSize = sizeof(TransferBlock),
    };
    *block = empty;

    if (chain->lastBlock)
    {
        ((TransferBlock*)chain->lastBlock)->nextBlock = (u8*)block;
    }
    else
    {
        chain->firstBlock = (u8*)block;
    }
    chain->lastBlock = (u8*)block;
    chain->blockCount += 1;
    return block;
}

// NOTE: Gives the chain's first block back to the allocator.
static void xferPopBlock(TransferManager* queue, TransferChain* chain)
{
    u8* nextBlock = ((TransferBlock*)chain->firstBlock)->nextBlock;
    mmBlockFree(queue->blocks, chain->firstBlock);
    chain->blockCount -= 1;
    chain->firstBlock = nextBlock;
    if (!chain->firstBlock)
    {
        chain->lastBlock = 0;
    }
}

// NOTE: entrySize bytes at the end of the last block, or of a new one when they don't fit. 0 when no block is left.
static TransferEntry* xferPushEntry(TransferManager* queue, TransferChain* chain, uptr entrySize)
{
    TransferBlock* block = (TransferBlock*)chain->lastBlock;
    if (!block || block->usedSize + entrySize > XFER_BLOCK_SIZE)
    {
        block = xferPushBlock(queue, chain);
        if (!block)
        {
            return 0;
        }
    }

    TransferEntry* entry = (TransferEntry*)((u8*)block + block->usedSize);
    block->usedSize += entrySize;
    block->liveCount += 1;
    return entry;
}

// NOTE: Leaves a hole; blocks at the front with no live entry go back to the allocator.
static void xferPopEntry(TransferManager* queue, TransferChain* chain, u8* block, TransferEntry* entry)
{
    Assert(!entry->isRemoved);
    entry->isRemoved = 1;
    ((TransferBlock*)block)->liveCount -= 1;

    while (chain->firstBlock && !((TransferBlock*)chain->firstBlock)->liveCount)
    {
        xferPopBlock(queue, chain);
    }
}

// NOTE: The next live entry from offset in block on, following the chain's blocks; 0 at its end. block stays the
// returned entry's block.
static TransferEntry* xferNextEntry(u8** block, uptr* offset)
{
    while (*block)
    {
        TransferBlock* header = (TransferBlock*)*block;
        if (*offset >= header->usedSize)
        {
            *block = header->nextBlock;
            *offset = sizeof(TransferBlock);
            continue;
        }

        TransferEntry* entry = (TransferEntry*)(*block + *offset);
        *offset += entry->entrySize;
        if (!entry->isRemoved)
        {
            return entry;
        }
    }
    return 0;
}

static TransferEntry* xferAppend(TransferManager* queue, TransferChain* chain, TransferEntry values, Str32 remotePath, Str32 localPath)
{
    uptr textLength = remotePath.size + localPath.size;
    uptr entrySize = AlignTo(sizeof(TransferEntry) + textLength * sizeof(u32), u64);
    TransferEntry* entry = xferPushEntry(queue, chain, entrySize);
    if (!entry)
    {
        return 0;
    }

    *entry = values;
    entry->entrySize = entrySize;
    entry->isRemoved = 0;
    entry->remotePathLength = (u32)remotePath.size;
    entry->localPathLength = (u32)localPath.size;

    u32* text = xferGetEntryText(entry);
    // NOTE: An empty text may have no data, and memcpy wants a valid pointer even for 0 bytes.
    if (remotePath.size)
    {
        memcpy(text, remotePath.data, remotePath.size * sizeof(u32));
    }
    if (localPath.size)
    {
        memcpy(text + remotePath.size, localPath.data, localPath.size * sizeof(u32));
    }
    chain->entryCount += 1;
    chain->uploadCount += values.direction == TransferDirection_Upload;
    chain->size += values.size;
    return entry;
}

static void xferRemove(TransferManager* queue, TransferChain* chain, u8* block, TransferEntry* entry)
{
    chain->entryCount -= 1;
    chain->uploadCount -= entry->direction == TransferDirection_Upload;
    chain->size -= entry->size;
    xferPopEntry(queue, chain, block, entry);
}

static Str32 xferGetRemotePath(TransferEntry* entry)
{
    Str32 path =
    {
        .data = xferGetEntryText(entry),
        .size = entry->remotePathLength,
    };
    return path;
}

static Str32 xferGetLocalPath(TransferEntry* entry)
{
    Str32 path =
    {
        .data = xferGetEntryText(entry) + entry->remotePathLength,
        .size = entry->localPathLength,
    };
    return path;
}

static Str32 xferGetActiveRemotePath(ActiveTransfer* active)
{
    Str32 path =
    {
        .data = active->text,
        .size = active->remotePathLength,
    };
    return path;
}

static Str32 xferGetActiveLocalPath(ActiveTransfer* active)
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
    uptr fileOffset;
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

static void xferPushHistory(TransferRing* history, TransferRow row, uptr offset)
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
    slot->row = row;
    slot->fileOffset = offset;
    history->size += row.size;
    history->bytesDone += row.bytesDone;
    history->nextSlot = (index + 1) % history->capacity;
    if (history->entryCount == history->capacity)
    {
        history->windowOffset = history->slots[history->nextSlot].fileOffset;
    }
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
    uptr offset = isDone ? queue->db.done.size : queue->db.failed.size;
    if (!history->hasFileError)
    {
        if (isDone)
        {
            history->hasFileError = !tdbAppendDone(&queue->db, queue->scratch.first, &row);
        }
        else
        {
            history->hasFileError = !tdbAppendFailed(&queue->db, queue->scratch.first, &row);
        }
    }
    xferPushHistory(history, row, offset);
}

static void xferFinish(TransferManager* queue, TransferRow row, uptr offset)
{
    xferRecord(queue, row);
    TransferRing* history = row.state == TransferState_Done ? &queue->done : &queue->failed;
    if (history->hasFileError || !tdbSetState(&queue->db, offset, &row))
    {
        queue->hasPendingFileError = 1;
    }
}

static void xferResetHistory(TransferRing* history)
{
    history->entryCount = 0;
    history->nextSlot = 0;
    history->windowOffset = 0;
    history->wasClearedAsCorrupt = 0;
    history->size = 0;
    history->bytesDone = 0;
}

static b32 xferLoadHistory(TransferManager* queue, TransferRing* history, uptr chunkSize)
{
    xferResetHistory(history);
    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "history window");
    SysFile* file = history == &queue->done ? &queue->db.done : &queue->db.failed;
    TransferDbWindow window;
    b32 ok = tdbGetWindow(file, scratch, history->capacity, chunkSize, &window);
    if (window.exceedsLimit)
    {
        ok = tdbClear(file);
        history->wasClearedAsCorrupt = ok;
    }
    else if (ok)
    {
        history->windowOffset = window.offset;
        TransferReader reader;
        ok = tdbBeginRead(&reader, scratch, *file, window.offset);
        while (ok && tdbNextLine(&reader))
        {
            MemoryStackMark lineMark = mmStackGetMarkNamed(scratch, "history text");
            TransferRow row = {0};
            b32 valid = history == &queue->done ? tdbReadDone(&reader, &row) : tdbReadFailed(&reader, &row);
            if (valid)
            {
                row.transferId = queue->nextTransferId++;
                xferPushHistory(history, row, reader.offset);
            }
            mmStackRewind(scratch, lineMark);
        }
        if (!ok || reader.failed)
        {
            xferResetHistory(history);
            ok = 0;
        }
        if (ok && window.hasTornLine)
        {
            ok = tdbTrimTornLine(file, window.completeSize);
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

b32 xferCreate(TransferManager* queue, BlockAllocator* blocks, Scratch scratch, MemoryStack* permanent,
    Str8 pendingPath, Str8 donePath, Str8 failedPath)
{
    Assert(blocks->blockSize == XFER_BLOCK_SIZE);
    queue->hasPendingFileError = 0;
    if (!tdbOpen(&queue->db, scratch.first, pendingPath, donePath, failedPath))
    {
        return 0;
    }

    queue->blocks = blocks;
    queue->scratch = scratch;
    queue->lastPollTime = 0.0;
    queue->hasUploadSucceeded = 0;
    queue->runningCount = 0;
    queue->nextTransferId = 0;

    xferCreateChain(&queue->pending);
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
    {
        queue->active[i].isUsed = 0;
    }
    mmStackGetMarkNamed(permanent, "history slots");
    return xferCreateHistory(queue, &queue->done, permanent, XFER_DONE_SLOT_COUNT) &&
        xferCreateHistory(queue, &queue->failed, permanent, XFER_FAILED_SLOT_COUNT);
}

static TransferEntry* xferEnqueue(TransferManager* queue, TransferRow row, uptr offset)
{
    TransferEntry values =
    {
        .lineOffset = offset,
        .direction = row.direction,
        .size = row.size,
        .transferId = queue->nextTransferId,
    };
    queue->nextTransferId += 1;
    return xferAppend(queue, &queue->pending, values, row.remotePath, row.localPath);
}

b32 xferAdd(TransferManager* queue, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size)
{
    if (!queue->remoteName.size || queue->hasPendingFileError ||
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
    uptr offset = queue->db.pending.size;
    TransferEntry* entry = xferEnqueue(queue, row, offset);
    if (!entry)
    {
        return 0;
    }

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
    b32 ok = tdbAppendPending(&queue->db, scratch, &row, metadata);
    mmStackRewind(scratch, mark);
    if (!ok)
    {
        xferRemove(queue, &queue->pending, queue->pending.lastBlock, entry);
        tdbTrimTornLine(&queue->db.pending, offset);
        queue->hasPendingFileError = 1;
    }
    return ok;
}

static b32 xferRestoreEntry(TransferManager* queue, TransferRow row, PendingMetadata metadata, uptr offset,
    Str32* names, u32 nameCount, u32* selected)
{
    if (row.remotePath.size + row.localPath.size > XFER_MAX_TEXT_LENGTH)
    {
        return 1;
    }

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
        xferFinish(queue, row, offset);
        return !queue->hasPendingFileError;
    }

    if (queue->pending.entryCount && index != *selected)
    {
        return 0;
    }
    *selected = index;
    return xferEnqueue(queue, row, offset) != 0;
}

b32 xferLoadPending(TransferManager* queue, Str32* names, u32 nameCount, u32* selected)
{
    SysFile* file = &queue->db.pending;
    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "pending scan");
    TransferReader reader;
    b32 ok = tdbBeginRead(&reader, scratch, *file, 0);
    while (ok && tdbNextLine(&reader))
    {
        MemoryStackMark lineMark = mmStackGetMarkNamed(scratch, "pending entry");
        TransferRow row = {0};
        PendingMetadata metadata;
        if (tdbReadPending(&reader, &row, &metadata))
        {
            ok = xferRestoreEntry(queue, row, metadata, reader.offset, names, nameCount, selected);
        }
        mmStackRewind(scratch, lineMark);
    }
    mmStackRewind(scratch, mark);

    if (!ok || reader.failed)
    {
        return 0;
    }
    if (!queue->pending.entryCount && file->size)
    {
        return tdbClear(file);
    }
    if (reader.completeSize < file->size)
    {
        return tdbTrimTornLine(file, reader.completeSize);
    }
    return 1;
}

// NOTE: A finished job moves its transfer to done or failed, with rclone's error copied into the entry.
static void xferFinishJobCall(TransferManager* queue, ActiveTransfer* active, RcloneCopyJob* job)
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
        .direction = active->direction,
        .state = hasFailed ? TransferState_Failed : TransferState_Done,
        .size = active->size,
        .bytesDone = hasFailed ? active->bytesDone : active->size,
        .transferId = active->transferId,
        .remotePath = xferGetActiveRemotePath(active),
        .localPath = xferGetActiveLocalPath(active),
        .error = job->error,
    };
    xferFinish(queue, row, active->lineOffset);
    active->isUsed = 0;
    queue->runningCount -= 1;
    queue->hasUploadSucceeded |= !hasFailed && row.direction == TransferDirection_Upload;
}

static TransferEntry* xferGetPendingHead(TransferManager* queue)
{
    u8* block = queue->pending.firstBlock;
    uptr offset = sizeof(TransferBlock);
    return xferNextEntry(&block, &offset);
}

// NOTE: Moves the head of pending into a free slot and starts its job.
static void xferStartNext(TransferManager* queue, const RemoteConnection* connection)
{
    ActiveTransfer* active = 0;
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT && !active; i += 1)
    {
        active = queue->active[i].isUsed ? 0 : &queue->active[i];
    }
    Assert(active);

    TransferEntry* entry = xferGetPendingHead(queue);
    active->lineOffset = entry->lineOffset;
    active->isUsed = 1;
    active->direction = entry->direction;
    active->size = entry->size;
    active->bytesDone = 0;
    active->jobId = 0;
    active->remotePathLength = entry->remotePathLength;
    active->localPathLength = entry->localPathLength;
    active->transferId = entry->transferId;
    memcpy(active->text, xferGetEntryText(entry), (entry->remotePathLength + entry->localPathLength) * sizeof(u32));
    xferRemove(queue, &queue->pending, queue->pending.firstBlock, entry);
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
    Str32 remotePath = xferGetActiveRemotePath(active);
    Str32 localPath = xferGetActiveLocalPath(active);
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
            ActiveTransfer* active = &queue->active[i];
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

    while (queue->runningCount < XFER_MAX_RUNNING_COUNT && queue->pending.entryCount)
    {
        xferStartNext(queue, connection);
    }

    b32 isUploadActive = queue->pending.uploadCount != 0;
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
    {
        isUploadActive |= queue->active[i].isUsed && queue->active[i].direction == TransferDirection_Upload;
    }
    result.isActive = queue->runningCount || queue->pending.entryCount;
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
    return queue->runningCount + queue->pending.entryCount;
}

TransferRowIterator xferBeginRows(TransferManager* queue, u32 firstRow)
{
    TransferRowIterator rows =
    {
        .queue = queue,
        .block = queue->pending.firstBlock,
        .offset = sizeof(TransferBlock),
    };
    u32 rowsLeft = firstRow;
    if (rowsLeft < queue->runningCount)
    {
        while (rowsLeft || !queue->active[rows.activeIndex].isUsed)
        {
            rowsLeft -= queue->active[rows.activeIndex].isUsed;
            rows.activeIndex += 1;
        }
        return rows;
    }
    rows.activeIndex = XFER_MAX_RUNNING_COUNT;
    rowsLeft -= queue->runningCount;

    if (rowsLeft >= queue->pending.entryCount)
    {
        rows.block = 0;
        return rows;
    }

    while (rowsLeft >= ((TransferBlock*)rows.block)->liveCount)
    {
        rowsLeft -= (u32)((TransferBlock*)rows.block)->liveCount;
        rows.block = ((TransferBlock*)rows.block)->nextBlock;
    }

    for (; rowsLeft; rowsLeft -= 1)
    {
        xferNextEntry(&rows.block, &rows.offset);
    }
    return rows;
}

b32 xferNextRow(TransferRowIterator* rows, TransferRow* row)
{
    TransferRow empty = {0};
    *row = empty;
    while (rows->activeIndex < XFER_MAX_RUNNING_COUNT)
    {
        u32 activeIndex = rows->activeIndex;
        ActiveTransfer* active = &rows->queue->active[activeIndex];
        rows->activeIndex += 1;
        if (active->isUsed)
        {
            row->state = TransferState_Running;
            row->direction = active->direction;
            row->remotePath = xferGetActiveRemotePath(active);
            row->localPath = xferGetActiveLocalPath(active);
            row->size = active->size;
            row->bytesDone = active->bytesDone;
            row->activeIndex = activeIndex;
            row->transferId = active->transferId;
            return 1;
        }
    }

    TransferEntry* entry = xferNextEntry(&rows->block, &rows->offset);
    if (!entry)
    {
        return 0;
    }
    row->state = TransferState_Queued;
    row->direction = entry->direction;
    row->remotePath = xferGetRemotePath(entry);
    row->localPath = xferGetLocalPath(entry);
    row->size = entry->size;
    row->block = rows->block;
    row->entry = entry;
    row->transferId = entry->transferId;
    return 1;
}

void xferCancel(TransferManager* queue, const TransferRow* row)
{
    if (row->state != TransferState_Running && row->state != TransferState_Queued)
    {
        return;
    }
    TransferRow canceled = *row;
    canceled.state = TransferState_Canceled;
    canceled.block = 0;
    canceled.entry = 0;
    if (row->state == TransferState_Running)
    {
        ActiveTransfer* active = &queue->active[row->activeIndex];
        rcJobStop(queue->scratch.first, active->jobId);
        active->isUsed = 0;
        queue->runningCount -= 1;
    }
    uptr offset = row->entry ? row->entry->lineOffset : queue->active[row->activeIndex].lineOffset;
    xferFinish(queue, canceled, offset);
    if (row->state == TransferState_Queued)
    {
        xferRemove(queue, &queue->pending, row->block, row->entry);
    }
}

void xferCancelAll(TransferManager* queue)
{
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
    {
        ActiveTransfer* active = &queue->active[i];
        if (active->isUsed)
        {
            TransferRow row =
            {
                .state = TransferState_Running,
                .direction = active->direction,
                .remotePath = xferGetActiveRemotePath(active),
                .localPath = xferGetActiveLocalPath(active),
                .size = active->size,
                .bytesDone = active->bytesDone,
                .activeIndex = i,
                .transferId = active->transferId,
            };
            xferCancel(queue, &row);
        }
    }

    while (queue->pending.entryCount)
    {
        TransferEntry* entry = xferGetPendingHead(queue);
        TransferRow row =
        {
            .state = TransferState_Queued,
            .direction = entry->direction,
            .remotePath = xferGetRemotePath(entry),
            .localPath = xferGetLocalPath(entry),
            .size = entry->size,
            .block = queue->pending.firstBlock,
            .entry = entry,
            .transferId = entry->transferId,
        };
        xferCancel(queue, &row);
    }
}

void xferClearFinished(TransferManager* queue)
{
    TransferRing* histories[] = {&queue->done, &queue->failed};
    for (u32 i = 0; i < ArrayCount(histories); i += 1)
    {
        TransferRing* history = histories[i];
        SysFile* file = history == &queue->done ? &queue->db.done : &queue->db.failed;
        history->hasFileError = !tdbClear(file);
        if (!history->hasFileError)
        {
            xferResetHistory(history);
        }
    }
}

#undef MM_SCOPE_NAME
