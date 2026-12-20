#pragma once

// Transfer queue: downloads and uploads of single files, each its own rclone job. Update it every update on the main
// thread.
//
//     xferCreate(&queue, &blocks, scratch, permanent, pendingPath, donePath, failedPath);
//     xferLoadPending(&queue, names, nameCount, &selected);
//     queue.remoteName = names[selected];
//     xferAdd(&queue, TransferDirection_Download, Str32Lit("bucket/a.txt"), localPath, size);
//     TransferUpdateResult result = xferUpdate(&queue, &connection, sysGetSeconds());   // starts and polls the jobs
//     TransferRowIterator rows = xferBeginRows(&queue, firstRow);
//     TransferRow row;
//     TransferRow pressedRow;
//     while (xferNextRow(&rows, &row)) { ... pressedRow = row; }   // the last call clears row
//     xferCancel(&queue, &pressedRow);   xferClearFinished(&queue);
//
// A transfer lives in one of four collections and moves between them by copy:
// - Pending: a FIFO in a chain of blocks. A transfer starts from its head; a block goes back to the allocator once
//   every entry in it has left.
// - Active: XFER_MAX_RUNNING_COUNT fixed slots, one per running rclone job.
// - Done and failed (including canceled): newest first in rings backed by append-only JSON lines.
// Pending rows list active jobs first. Every job runs on the connection xferUpdate gets, so
// the caller keeps the remote fixed while anything is pending or running.

#include "TransferDb.h"
#include "Memory.h"
#include "RemoteFileSource.h"

#define XFER_MAX_RUNNING_COUNT 4
#define XFER_POLL_INTERVAL 0.2 // NOTE: Seconds between polls of the running jobs.
#define XFER_BLOCK_SIZE Kilobytes(64) // NOTE: The block allocator's block size.
#define XFER_DONE_SLOT_COUNT 2048
#define XFER_FAILED_SLOT_COUNT 1024
#define XFER_REMOTE_LENGTH (63 + 1 + 1024) // NOTE: Bucket, slash, key.
#define XFER_LOCAL_LENGTH 2048
#define XFER_ERROR_LENGTH 1024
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

typedef struct TransferEntry TransferEntry;

// NOTE: A list of entries in blocks.
typedef struct TransferChain
{
    u8* firstBlock;
    u8* lastBlock;
    u32 entryCount; // NOTE: Entries that aren't holes.
    u32 uploadCount; // NOTE: Of entryCount.
    u32 blockCount;
    uptr size; // NOTE: Bytes to copy, summed over the entries.
} TransferChain;

typedef struct ActiveTransfer
{
    uptr lineOffset;
    b32 isUsed;
    TransferDirection direction;
    uptr size;
    uptr bytesDone;
    i64 jobId;
    u32 remotePathLength;
    u32 localPathLength;
    u32 transferId;
    u32 text[XFER_MAX_TEXT_LENGTH]; // NOTE: The remote path, then the local path.
} ActiveTransfer;

typedef struct TransferSlot TransferSlot;

typedef struct TransferHistory
{
    TransferDb db;
    uptr windowOffset;
    TransferSlot* slots;
    u32 (*errors)[XFER_ERROR_LENGTH]; // NOTE: Failed only.
    u32 capacity;
    u32 entryCount;
    u32 nextSlot;
    uptr size;
    uptr bytesDone;
    b32 hasFileError;
    b32 wasClearedAsCorrupt;
} TransferHistory;

typedef struct TransferQueue
{
    BlockAllocator* blocks;
    Scratch scratch; // NOTE: Calls and history use first. Job errors wait on second until copied.
    f64 lastPollTime; // NOTE: Seconds.
    b32 hasUploadSucceeded; // NOTE: An upload ended done since didUploadsFinish was last reported.
    u32 runningCount;
    u32 nextTransferId;
    TransferDb pendingDb;
    b32 hasPendingFileError;
    Str32 remoteName; // NOTE: Borrowed from the selected remote while adding transfers.
    TransferChain pending;
    TransferHistory failed;
    TransferHistory done;
    ActiveTransfer active[XFER_MAX_RUNNING_COUNT];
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
    u32 transferId; // NOTE: Given when added, kept through every move: an id for its row's widgets.
    u8* block; // NOTE: While queued, its entry's block,
    TransferEntry* entry; // NOTE: and its entry.
} TransferRow;

typedef struct TransferRowIterator
{
    TransferQueue* queue;
    u32 activeIndex;
    u8* block;
    uptr offset; // NOTE: Bytes into block.
} TransferRowIterator;

// blocks hands out XFER_BLOCK_SIZE blocks; scratch's stacks outlive the queue.
b32 xferCreate(TransferQueue* queue, BlockAllocator* blocks, Scratch scratch, MemoryStack* permanent, Str8 pendingPath, Str8 donePath, Str8 failedPath);
b32 xferLoadPending(TransferQueue* queue, Str32* names, u32 nameCount, u32* selected);
// Set remoteName before adding. Returns 0 on allocation or file failure.
b32 xferAdd(TransferQueue* queue, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size);
// Polls the running jobs every XFER_POLL_INTERVAL seconds (now, from sysGetSeconds) and starts pending ones in free
// slots, on connection.
TransferUpdateResult xferUpdate(TransferQueue* queue, const RemoteConnection* connection, f64 now);
// Bytes copied and bytes to copy, summed over every transfer the rows list.
void xferGetBytes(TransferQueue* queue, uptr* bytesDone, uptr* size);
// Running and pending rows. Cancel after iteration.
u32 xferGetRowCount(TransferQueue* queue);
TransferRow xferGetHistoryRow(TransferHistory* history, u32 index);
TransferRowIterator xferBeginRows(TransferQueue* queue, u32 firstRow);
b32 xferNextRow(TransferRowIterator* rows, TransferRow* row);
// A pending or running transfer becomes canceled, in failed; rclone stops its job.
void xferCancel(TransferQueue* queue, const TransferRow* row);
void xferCancelAll(TransferQueue* queue);
// Truncates both files and resets their rings.
void xferClearFinished(TransferQueue* queue);
