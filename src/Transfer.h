#pragma once

// Transfer queue: downloads and uploads of single files, each its own rclone job. Update it every update on the main
// thread.
//
//     xferCreate(&queue, scratch, permanent, exeDirectory, isScript);
//     xferLoadPending(&queue, names, nameCount, &selected);
//     queue.remoteName = names[selected];
//     xferAdd(&queue, TransferDirection_Download, Str32Lit("bucket/a.txt"), localPath, size);
//     TransferUpdateResult result = xferUpdate(&queue, &connection, sysGetSeconds());   // starts and polls the jobs
//     TransferRow row = xferGetRow(&queue, index, frame);
//     xferCancel(&queue, &row);   xferClearFinished(&queue);
//
// Record IDs belong to one file and survive a restart. The UI transferId is independent.
// A transfer lives in one of four collections and moves between them by copy:
// - Pending: the first 2048 waiting transfers in file order. Refill from disk as slots open.
// - Active: XFER_MAX_RUNNING_COUNT fixed slots, one per running rclone job.
// - Done and failed (including canceled): newest first in rings backed by append-only JSON lines.
// Every one of them holds TransferRecords: 4 KB each, texts in UTF-8. Rows convert to UTF-32 as they are read.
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
#define XFER_RECORD_TEXT_SIZE 4036 // NOTE: Fills a TransferRecord up to 4 KB.
#define XFER_ERROR_RESERVED_SIZE 512
#define XFER_MAX_PATHS_SIZE (XFER_RECORD_TEXT_SIZE - XFER_ERROR_RESERVED_SIZE) // NOTE: Both paths, UTF-8.

typedef enum TransferDirection
{
    TransferDirection_Download,
    TransferDirection_Upload,
    TransferDirection_Count
} TransferDirection;

typedef struct TransferRecord
{
    TransferDbId dbId;
    uptr size;
    uptr bytesDone;
    i64 jobId; // NOTE: Active slots only.
    b32 isUsed; // NOTE: Active slots only.
    TransferState state;
    TransferDirection direction;
    u32 transferId;
    u32 remotePathSize;
    u32 localPathSize;
    u32 errorSize;
    u8 text[XFER_RECORD_TEXT_SIZE]; // NOTE: UTF-8: the remote path, the local path, the error.
} TransferRecord;
_Static_assert(sizeof(TransferRecord) == Kilobytes(4), "XFER_RECORD_TEXT_SIZE must fill the record");

typedef struct PendingTransfers
{
    TransferRecord* slots[XFER_PENDING_SLOT_COUNT]; // NOTE: FIFO order, followed by free slots.
    TransferDbId nextRecord;
    u32 visibleCount;
    u32 entryCount; // NOTE: Includes transfers beyond the visible window.
    u32 uploadCount;
    uptr size;
} PendingTransfers;

typedef struct TransferRing
{
    TransferDbId firstRecordId;
    TransferRecord* slots;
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
    TransferRecord active[XFER_MAX_RUNNING_COUNT];
} TransferManager;

typedef struct TransferUpdateResult
{
    b32 isActive; // NOTE: A transfer is pending or running: keep updating.
    b32 didUploadsFinish; // NOTE: 1 on the first update no upload is pending or running, when one ended done since.
} TransferUpdateResult;

// NOTE: One row of the transfers list, a copy. Read from the queue, its texts are on the stack given to the getter.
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
// 1 when a record holds both paths whole.
b32 xferDoPathsFit(Str32 remotePath, Str32 localPath);
// Set remoteName before adding. Returns 0 when the paths don't fit, or on allocation or file failure.
b32 xferAdd(TransferManager* queue, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size);
// Polls the running jobs every XFER_POLL_INTERVAL seconds (now, from sysGetSeconds) and starts pending ones in free
// slots, on connection.
TransferUpdateResult xferUpdate(TransferManager* queue, const RemoteConnection* connection, f64 now);
// Bytes copied and bytes to copy, including waiting transfers beyond the visible window.
void xferGetBytes(TransferManager* queue, uptr* bytesDone, uptr* size);
// Running and pending rows. Cancel after iteration.
u32 xferGetRowCount(TransferManager* queue);
TransferRow xferGetHistoryRow(TransferRing* history, u32 index, MemoryStack* stack);
TransferRow xferGetRow(TransferManager* queue, u32 index, MemoryStack* stack);
// A pending or running transfer becomes canceled, in failed; rclone stops its job.
void xferCancel(TransferManager* queue, const TransferRow* row);
void xferCancelAll(TransferManager* queue);
// Truncates both files and resets their rings.
void xferClearFinished(TransferManager* queue);
