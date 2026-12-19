#define MM_SCOPE_NAME "Transfer"

#include "Transfer.h"
#include "Rclone.h"

#include <string.h>

// NOTE: A chain entry: this header, then the remote path, the local path and the error, as u32 characters.
struct TransferEntry
{
    uptr entrySize; // NOTE: Bytes, header and texts, rounded up to 8.
    TransferDirection direction;
    TransferState state;
    b32 isRemoved; // NOTE: A hole: the transfer moved to another collection.
    u32 errorLength;
    uptr size; // NOTE: Bytes to copy, as known when added.
    uptr bytesDone; // NOTE: When it failed or was canceled.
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
static TransferBlock* xferPushBlock(TransferQueue* queue, TransferChain* chain)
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
static void xferPopBlock(TransferQueue* queue, TransferChain* chain)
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

static void xferFreeChain(TransferQueue* queue, TransferChain* chain)
{
    while (chain->firstBlock)
    {
        xferPopBlock(queue, chain);
    }
    xferCreateChain(chain);
}

// NOTE: entrySize bytes at the end of the last block, or of a new one when they don't fit. 0 when no block is left.
static TransferEntry* xferPushEntry(TransferQueue* queue, TransferChain* chain, uptr entrySize)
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
static void xferPopEntry(TransferQueue* queue, TransferChain* chain, u8* block, TransferEntry* entry)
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

// NOTE: An error that doesn't fit beside the paths is cut. 0 when no block is left.
static b32 xferAppend(TransferQueue* queue, TransferChain* chain, TransferEntry values, Str32 remotePath, Str32 localPath, Str32 error)
{
    Assert(remotePath.size + localPath.size <= XFER_MAX_TEXT_LENGTH);
    uptr errorLength = error.size;
    if (remotePath.size + localPath.size + errorLength > XFER_MAX_TEXT_LENGTH)
    {
        errorLength = XFER_MAX_TEXT_LENGTH - remotePath.size - localPath.size;
    }

    uptr textLength = remotePath.size + localPath.size + errorLength;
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
    entry->errorLength = (u32)errorLength;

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
    if (errorLength)
    {
        memcpy(text + remotePath.size + localPath.size, error.data, errorLength * sizeof(u32));
    }

    chain->entryCount += 1;
    chain->uploadCount += values.direction == TransferDirection_Upload;
    chain->size += values.size;
    chain->bytesDone += values.bytesDone;
    return 1;
}

static void xferRemove(TransferQueue* queue, TransferChain* chain, u8* block, TransferEntry* entry)
{
    chain->entryCount -= 1;
    chain->uploadCount -= entry->direction == TransferDirection_Upload;
    chain->size -= entry->size;
    chain->bytesDone -= entry->bytesDone;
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

static Str32 xferGetError(TransferEntry* entry)
{
    Str32 error =
    {
        .data = xferGetEntryText(entry) + entry->remotePathLength + entry->localPathLength,
        .size = entry->errorLength,
    };
    return error;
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

// NOTE: No block left to keep a transfer in: rare enough that stopping everything beats losing single transfers.
static void xferStopAll(TransferQueue* queue)
{
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
    {
        ActiveTransfer* active = &queue->active[i];
        if (active->isUsed)
        {
            rcJobStop(queue->scratch.first, active->jobId);
            active->isUsed = 0;
        }
    }
    queue->runningCount = 0;

    xferFreeChain(queue, &queue->pending);
    xferFreeChain(queue, &queue->failed);
    xferFreeChain(queue, &queue->done);
    queue->hasRunOutOfBlocks = 1;
}

void xferCreate(TransferQueue* queue, BlockAllocator* blocks, Scratch scratch)
{
    Assert(blocks->blockSize == XFER_BLOCK_SIZE);
    queue->blocks = blocks;
    queue->scratch = scratch;
    queue->lastPollTime = 0.0;
    queue->hasUploadSucceeded = 0;
    queue->hasRunOutOfBlocks = 0;
    queue->runningCount = 0;
    queue->nextTransferId = 0;

    xferCreateChain(&queue->pending);
    xferCreateChain(&queue->failed);
    xferCreateChain(&queue->done);
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT; i += 1)
    {
        queue->active[i].isUsed = 0;
    }
}

b32 xferAdd(TransferQueue* queue, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size)
{
    if (remotePath.size + localPath.size > XFER_MAX_TEXT_LENGTH)
    {
        return 0;
    }

    TransferEntry values =
    {
        .direction = direction,
        .state = TransferState_Queued,
        .size = size,
        .transferId = queue->nextTransferId,
    };
    queue->nextTransferId += 1;
    Str32 noError = {0};
    return xferAppend(queue, &queue->pending, values, remotePath, localPath, noError);
}

// NOTE: A finished job moves its transfer to done or failed, with rclone's error copied into the entry.
static void xferFinishJobCall(TransferQueue* queue, ActiveTransfer* active, RcloneCopyJob* job)
{
    if (!job->finished)
    {
        active->jobId = job->id;
        active->bytesDone = job->bytesDone < active->size ? job->bytesDone : active->size;
        return;
    }

    b32 hasFailed = job->error.size != 0;
    TransferEntry values =
    {
        .direction = active->direction,
        .state = hasFailed ? TransferState_Failed : TransferState_Done,
        .size = active->size,
        .bytesDone = hasFailed ? active->bytesDone : active->size,
        .transferId = active->transferId,
    };
    TransferChain* chain = hasFailed ? &queue->failed : &queue->done;
    Str32 remotePath = xferGetActiveRemotePath(active);
    Str32 localPath = xferGetActiveLocalPath(active);
    active->isUsed = 0;
    queue->runningCount -= 1;
    // NOTE: Before a possible stop: the upload is in the bucket either way, so its folder is listed again.
    queue->hasUploadSucceeded |= !hasFailed && values.direction == TransferDirection_Upload;
    if (!xferAppend(queue, chain, values, remotePath, localPath, job->error))
    {
        xferStopAll(queue);
    }
}

static TransferEntry* xferGetPendingHead(TransferQueue* queue)
{
    u8* block = queue->pending.firstBlock;
    uptr offset = sizeof(TransferBlock);
    return xferNextEntry(&block, &offset);
}

// NOTE: Moves the head of pending into a free slot and starts its job.
static void xferStartNext(TransferQueue* queue, const RemoteConnection* connection)
{
    ActiveTransfer* active = 0;
    for (u32 i = 0; i < XFER_MAX_RUNNING_COUNT && !active; i += 1)
    {
        active = queue->active[i].isUsed ? 0 : &queue->active[i];
    }
    Assert(active);

    TransferEntry* entry = xferGetPendingHead(queue);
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

TransferUpdateResult xferUpdate(TransferQueue* queue, const RemoteConnection* connection, f64 now)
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
    result.didRunOutOfBlocks = queue->hasRunOutOfBlocks;
    queue->hasRunOutOfBlocks = 0;
    return result;
}

void xferGetBytes(TransferQueue* queue, uptr* bytesDone, uptr* size)
{
    *bytesDone = queue->pending.bytesDone + queue->failed.bytesDone + queue->done.bytesDone;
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

u32 xferGetRowCount(TransferQueue* queue)
{
    return queue->runningCount + queue->pending.entryCount + queue->failed.entryCount + queue->done.entryCount;
}

static TransferChain* xferGetRowChain(TransferQueue* queue, u32 chainIndex)
{
    TransferChain* chains[XFER_ROW_CHAIN_COUNT] = {&queue->pending, &queue->failed, &queue->done};
    return chains[chainIndex];
}

TransferRowIterator xferBeginRows(TransferQueue* queue, u32 firstRow)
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

    // NOTE: Whole chains, then whole blocks by their live counts, then entries inside one block.
    TransferChain* chain = &queue->pending;
    while (rowsLeft >= chain->entryCount)
    {
        rowsLeft -= chain->entryCount;
        rows.chainIndex += 1;
        if (rows.chainIndex == XFER_ROW_CHAIN_COUNT)
        {
            rows.block = 0;
            return rows;
        }
        chain = xferGetRowChain(queue, rows.chainIndex);
        rows.block = chain->firstBlock;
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

    while (rows->chainIndex < XFER_ROW_CHAIN_COUNT)
    {
        TransferEntry* entry = xferNextEntry(&rows->block, &rows->offset);
        if (entry)
        {
            row->state = entry->state;
            row->direction = entry->direction;
            row->remotePath = xferGetRemotePath(entry);
            row->localPath = xferGetLocalPath(entry);
            row->error = xferGetError(entry);
            row->size = entry->size;
            row->bytesDone = entry->bytesDone;
            row->block = rows->block;
            row->entry = entry;
            row->transferId = entry->transferId;
            return 1;
        }

        rows->chainIndex += 1;
        if (rows->chainIndex < XFER_ROW_CHAIN_COUNT)
        {
            rows->block = xferGetRowChain(rows->queue, rows->chainIndex)->firstBlock;
            rows->offset = sizeof(TransferBlock);
        }
    }
    return 0;
}

void xferCancel(TransferQueue* queue, const TransferRow* row)
{
    Str32 noError = {0};
    TransferEntry values =
    {
        .direction = row->direction,
        .state = TransferState_Canceled,
        .size = row->size,
        .bytesDone = row->bytesDone,
        .transferId = row->transferId,
    };
    if (row->state == TransferState_Running)
    {
        ActiveTransfer* active = &queue->active[row->activeIndex];
        rcJobStop(queue->scratch.first, active->jobId);
        b32 isAppended = xferAppend(queue, &queue->failed, values, row->remotePath, row->localPath, noError);
        active->isUsed = 0;
        queue->runningCount -= 1;
        if (!isAppended)
        {
            xferStopAll(queue);
        }
    }
    else if (row->state == TransferState_Queued)
    {
        // NOTE: Appended first: the row's texts are in the pending entry, which may go with its block.
        if (xferAppend(queue, &queue->failed, values, row->remotePath, row->localPath, noError))
        {
            xferRemove(queue, &queue->pending, row->block, row->entry);
        }
        else
        {
            xferStopAll(queue);
        }
    }
}

void xferCancelAll(TransferQueue* queue)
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

    // NOTE: Each cancel takes the head away, or stops everything when no block is left.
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

void xferRetry(TransferQueue* queue, const TransferRow* row)
{
    if (row->state != TransferState_Failed && row->state != TransferState_Canceled)
    {
        return;
    }

    TransferEntry values =
    {
        .direction = row->direction,
        .state = TransferState_Queued,
        .size = row->size,
        .transferId = row->transferId,
    };
    Str32 noError = {0};
    if (xferAppend(queue, &queue->pending, values, row->remotePath, row->localPath, noError))
    {
        xferRemove(queue, &queue->failed, row->block, row->entry);
    }
    else
    {
        xferStopAll(queue);
    }
}

void xferClearFinished(TransferQueue* queue)
{
    xferFreeChain(queue, &queue->failed);
    xferFreeChain(queue, &queue->done);
}

#undef MM_SCOPE_NAME
