#pragma once

// Transfer queue: downloads and uploads of single files, each its own rclone job. Update it every update on the main
// thread.
//
//     xferCreate(&queue, scratch, permanent, exeDirectory, isScript);
//     xferLoadPending(&queue, names, nameCount, &selected);
//     queue.remoteName = names[selected];
//     xferAdd(&queue, TransferDirection_Download, Str32Lit("bucket/a.txt"), localPath, size);
//     TransferUpdateResult result = xferUpdate(&queue, &connection, sysGetSeconds());   // starts and polls the jobs
//     TransferRow row = xferGetRow(&queue, index);
//     xferCancel(&queue, &row);   xferClearFinished(&queue);
//
// Record IDs belong to one file and survive a restart. The UI transferId is independent.
// A transfer lives in one of four collections and moves between them by copy:
// - Pending: the first 2048 waiting transfers in file order. Refill from disk as slots open.
// - Active: XFER_MAX_RUNNING_COUNT fixed slots, one per running rclone job.
// - Done and failed (including canceled): newest first in rings backed by append-only JSON lines.
// Pending rows list active jobs first. Every job runs on the connection xferUpdate gets, so
// the caller keeps the remote fixed while anything is pending or running.

#include "TransferDb.h"
#include "Memory.h"
#include "RemoteFileSource.h"

#define XFER_MAX_RUNNING_COUNT 4
#define XFER_POLL_INTERVAL 0.2 // NOTE: Seconds between polls of the running jobs.
#define XFER_PENDING_SLOT_COUNT 2048
#define XFER_DONE_SLOT_COUNT 2048
#define XFER_FAILED_SLOT_COUNT 1024
#define XFER_REMOTE_LENGTH (63 + 1 + 1024) // NOTE: Bucket, slash, key.
#define XFER_LOCAL_LENGTH 2048
#define XFER_ERROR_LENGTH 1024
#define XFER_MAX_TEXT_LENGTH 16352 // NOTE: Combined path limit used by existing pending files.

typedef enum TransferDirection
{
    TransferDirection_Download,
    TransferDirection_Upload,
    TransferDirection_Count
} TransferDirection;

typedef struct TransferItem
{
    TransferDbId dbId;
    b32 isUsed;
    TransferDirection direction;
    uptr size;
    uptr bytesDone;
    i64 jobId;
    u32 remotePathLength;
    u32 localPathLength;
    u32 transferId;
    u32 text[XFER_MAX_TEXT_LENGTH]; // NOTE: The remote path, then the local path.
} TransferItem;

typedef struct PendingTransfers
{
    TransferItem* slots[XFER_PENDING_SLOT_COUNT]; // NOTE: FIFO order, followed by free slots.
    TransferDbId nextRecord;
    u32 visibleCount;
    u32 entryCount; // NOTE: Includes transfers beyond the visible window.
    u32 uploadCount;
    uptr size;
} PendingTransfers;

typedef struct TransferSlot TransferSlot;

typedef struct TransferRing
{
    TransferDbId firstRecordId;
    TransferSlot* slots;
    u32 (*errors)[XFER_ERROR_LENGTH]; // NOTE: Failed only.
    u32 capacity;
    u32 entryCount;
    u32 nextSlot;
    uptr size;
    uptr bytesDone;
    b32 hasFileError;
    b32 wasClearedAsCorrupt;
} TransferRing;

typedef struct TransferManager
{
    Scratch scratch; // NOTE: Calls and history use first. Job errors wait on second until copied.
    f64 lastPollTime; // NOTE: Seconds.
    b32 hasUploadSucceeded; // NOTE: An upload ended done since didUploadsFinish was last reported.
    u32 runningCount;
    u32 nextTransferId;
    TransferDb db;
    b32 hasPendingFileError;
    Str32 remoteName; // NOTE: Borrowed from the selected remote while adding transfers.
    PendingTransfers pending;
    TransferRing failed;
    TransferRing done;
    TransferItem active[XFER_MAX_RUNNING_COUNT];
} TransferManager;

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
    u32 transferId; // NOTE: Given when first visible, kept through every move: an id for its row's widgets.
    u32 pendingIndex;
    TransferDbId dbId;
} TransferRow;

// Both scratch stacks outlive the queue.
b32 xferCreate(TransferManager* queue, Scratch scratch, MemoryStack* permanent, Str8 directory, b32 isScript);
b32 xferLoadPending(TransferManager* queue, Str32* names, u32 nameCount, u32* selected);
// Set remoteName before adding. Returns 0 on allocation or file failure.
b32 xferAdd(TransferManager* queue, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size);
// Polls the running jobs every XFER_POLL_INTERVAL seconds (now, from sysGetSeconds) and starts pending ones in free
// slots, on connection.
TransferUpdateResult xferUpdate(TransferManager* queue, const RemoteConnection* connection, f64 now);
// Bytes copied and bytes to copy, including waiting transfers beyond the visible window.
void xferGetBytes(TransferManager* queue, uptr* bytesDone, uptr* size);
// Running and pending rows. Cancel after iteration.
u32 xferGetRowCount(TransferManager* queue);
TransferRow xferGetHistoryRow(TransferRing* history, u32 index);
TransferRow xferGetRow(TransferManager* queue, u32 index);
// A pending or running transfer becomes canceled, in failed; rclone stops its job.
void xferCancel(TransferManager* queue, const TransferRow* row);
void xferCancelAll(TransferManager* queue);
// Truncates both files and resets their rings.
void xferClearFinished(TransferManager* queue);
