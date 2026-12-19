#pragma once

// Transfer queue: downloads and uploads of single files, each its own rclone job. Update it every update on the main
// thread.
//
//     xferCreate(&queue, &blocks, &frameStack);
//     xferAdd(&queue, TransferDirection_Download, Str32Lit("bucket/a.txt"), localPath, size);
//     TransferUpdateResult result = xferUpdate(&queue, &connection, sysGetSeconds());   // starts and polls the jobs
//     TransferRowIterator rows = xferBeginRows(&queue, firstRow);
//     TransferRow row;
//     while (xferNextRow(&rows, &row)) { ... }
//     xferCancel(&queue, &row);   xferRetry(&queue, &row);   xferClearFinished(&queue);
//
// A transfer lives in one of four collections and moves between them by copy:
// - Pending: a FIFO in a chain of blocks. A transfer starts from its head; a block goes back to the allocator once
//   every entry in it has left.
// - Active: XFER_MAX_RUNNING_COUNT fixed slots, one per running rclone job.
// - Failed (failed or canceled, with rclone's error) and done: chains of blocks, freed whole by xferClearFinished.
// An entry leaving the middle of a chain (a canceled pending one, a retried failed one) leaves a hole until its block
// goes. Rows list active, then pending, then failed, then done. Every job runs on the connection xferUpdate gets, so
// the caller keeps the remote fixed while anything is pending or running.

#include "Base.h"
#include "Memory.h"
#include "RemoteFileSource.h"

#define XFER_MAX_RUNNING_COUNT 4
#define XFER_POLL_INTERVAL 0.2 // NOTE: Seconds between polls of the running jobs.
#define XFER_BLOCK_SIZE Kilobytes(64) // NOTE: The block allocator's block size.
// NOTE: Characters of an entry's texts (both paths and the error): what fits in a block after its headers.
#define XFER_MAX_TEXT_LENGTH ((XFER_BLOCK_SIZE - 128) / sizeof(u32))

typedef enum TransferDirection
{
    TransferDirection_Download,
    TransferDirection_Upload,
    TransferDirection_Count
} TransferDirection;

typedef enum TransferState
{
    TransferState_Queued,
    TransferState_Running,
    TransferState_Done,
    TransferState_Failed,
    TransferState_Canceled,
    TransferState_Count
} TransferState;

// NOTE: A chain entry: this header, then the remote path, the local path and the error, as u32 characters.
typedef struct TransferEntry
{
    u32 entrySize; // NOTE: Bytes, header and texts, rounded up to 8.
    TransferDirection direction;
    TransferState state;
    b32 isRemoved; // NOTE: A hole: the transfer moved to another collection.
    uptr size; // NOTE: Bytes to copy, as known when added.
    uptr bytesDone; // NOTE: When it failed or was canceled.
    u32 remotePathLength;
    u32 localPathLength;
    u32 errorLength;
    u32 padding;
} TransferEntry;

// NOTE: A list of entries in blocks.
typedef struct TransferChain
{
    u8* firstBlock;
    u8* lastBlock;
    u32 entryCount; // NOTE: Entries that aren't holes.
    u32 uploadCount; // NOTE: Of entryCount.
    u32 blockCount;
} TransferChain;

typedef struct ActiveTransfer
{
    b32 isUsed;
    TransferDirection direction;
    uptr size;
    uptr bytesDone;
    i64 jobId;
    u32 remotePathLength;
    u32 localPathLength;
    u32 text[XFER_MAX_TEXT_LENGTH]; // NOTE: The remote path, then the local path.
} ActiveTransfer;

typedef struct TransferQueue
{
    BlockAllocator* blocks;
    MemoryStack* scratch;
    MemoryStack errorStack; // NOTE: Over errorBuffer: rclone's error, until it is copied into the failed entry.
    f64 lastPollTime; // NOTE: Seconds.
    b32 hasUploadSucceeded; // NOTE: An upload ended done since didUploadsFinish was last reported.
    u32 runningCount;
    TransferChain pending;
    TransferChain failed;
    TransferChain done;
    ActiveTransfer active[XFER_MAX_RUNNING_COUNT];
    u8 errorBuffer[XFER_MAX_TEXT_LENGTH * sizeof(u32)];
} TransferQueue;

typedef struct TransferUpdateResult
{
    b32 isActive; // NOTE: A transfer is pending or running: keep updating.
    b32 didUploadsFinish; // NOTE: 1 on the first update no upload is pending or running, when one ended done since.
} TransferUpdateResult;

// NOTE: One row of the transfers list. The texts point into the queue: valid until the queue changes.
typedef struct TransferRow
{
    TransferState state;
    TransferDirection direction;
    Str32 remotePath; // NOTE: "bucket/path".
    Str32 localPath; // NOTE: Absolute.
    Str32 error; // NOTE: When it failed: rclone's error text.
    uptr size;
    uptr bytesDone;
    u32 activeIndex; // NOTE: Its slot while running.
    u8* block; // NOTE: Otherwise its entry's block,
    TransferEntry* entry; // NOTE: and its entry.
} TransferRow;

typedef struct TransferRowIterator
{
    TransferQueue* queue;
    u32 activeIndex;
    u32 chainIndex; // NOTE: 0 pending, 1 failed, 2 done.
    u8* block;
    u32 offset; // NOTE: Bytes into block.
} TransferRowIterator;

// blocks hands out XFER_BLOCK_SIZE blocks; scratch outlives the queue.
void xferCreate(TransferQueue* queue, BlockAllocator* blocks, MemoryStack* scratch);
// Queues a transfer at the tail of pending. 0 when the paths don't fit in a block or no block is left.
b32 xferAdd(TransferQueue* queue, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size);
// Polls the running jobs every XFER_POLL_INTERVAL seconds (now, from sysGetSeconds) and starts pending ones in free
// slots, on connection.
TransferUpdateResult xferUpdate(TransferQueue* queue, const RemoteConnection* connection, f64 now);
// Rows: running, pending, failed and done transfers.
u32 xferGetRowCount(TransferQueue* queue);
// Rows from firstRow on. While iterating, don't change the queue: cancel or retry after the loop.
// TODO: Finding firstRow walks the chains from their start; an index per chain if long lists make that slow.
TransferRowIterator xferBeginRows(TransferQueue* queue, u32 firstRow);
b32 xferNextRow(TransferRowIterator* rows, TransferRow* row);
// A pending or running transfer becomes canceled, in failed; rclone stops its job.
void xferCancel(TransferQueue* queue, const TransferRow* row);
void xferCancelAll(TransferQueue* queue);
// A failed or canceled transfer is queued again at the tail of pending, from the start.
void xferRetry(TransferQueue* queue, const TransferRow* row);
// Frees the done and failed chains.
void xferClearFinished(TransferQueue* queue);
