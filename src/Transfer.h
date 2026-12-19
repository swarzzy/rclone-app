#pragma once

// Transfer queue: downloads and uploads of single files, each its own rclone job. At most XFER_MAX_RUNNING_COUNT run at
// a time; the rest wait in the order they were added. Update it every update on the main thread.
//
//     xferCreate(&queue, textStack, &frameStack);
//     xferAdd(&queue, &connection, TransferDirection_Download, Str32Lit("bucket/a.txt"), localPath, size);
//     TransferUpdateResult result = xferUpdate(&queue, sysGetSeconds());   // starts and polls the jobs
//     xferCancel(&queue, index);   xferRetry(&queue, index);   xferClearFinished(&queue);
//
// A transfer is queued, running, then done, failed (with rclone's error) or canceled. Retry queues a failed or canceled
// one again. The texts (paths, connections, errors) go on the queue's text stack, which starts over when the queue is
// empty.

#include "Base.h"
#include "Memory.h"
#include "RemoteFileSource.h"

#define XFER_MAX_TRANSFER_COUNT 10000
#define XFER_MAX_RUNNING_COUNT 4
#define XFER_POLL_INTERVAL 0.2 // NOTE: Seconds between polls of the running jobs.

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

typedef struct Transfer
{
    TransferDirection direction;
    TransferState state;
    Str32 remotePath; // NOTE: "bucket/path".
    Str32 localPath; // NOTE: Absolute.
    const RemoteConnection* connection; // NOTE: A copy on the text stack.
    uptr size; // NOTE: Bytes, as known when added.
    uptr bytesDone;
    i64 jobId; // NOTE: While running.
    Str32 error; // NOTE: When it failed: rclone's error text.
} Transfer;

typedef struct TransferQueue
{
    MemoryStack textStack;
    MemoryStackMark textStart;
    MemoryStack* scratch;
    const RemoteConnection* lastConnection; // NOTE: The last one copied, reused while transfers add with the same.
    f64 lastPollTime; // NOTE: Seconds.
    b32 hasUploadSucceeded; // NOTE: An upload ended done since didUploadsFinish was last reported.
    u32 transferCount;
    Transfer transfers[XFER_MAX_TRANSFER_COUNT];
} TransferQueue;

typedef struct TransferUpdateResult
{
    b32 isActive; // NOTE: A transfer is queued or running: keep updating.
    b32 didUploadsFinish; // NOTE: 1 on the first update no upload is queued or running, when one ended done since.
} TransferUpdateResult;

// The caller supplies a dedicated stack for the texts and a scratch stack that outlives the queue.
void xferCreate(TransferQueue* queue, MemoryStack textStack, MemoryStack* scratch);
// Queues a transfer; copies the paths and the connection. 0 when the queue or its text stack is full.
b32 xferAdd(TransferQueue* queue, const RemoteConnection* connection, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size);
// Polls the running jobs every XFER_POLL_INTERVAL seconds (now, from sysGetSeconds) and starts queued ones in free slots.
TransferUpdateResult xferUpdate(TransferQueue* queue, f64 now);
// A queued or running transfer becomes canceled; rclone stops its job.
void xferCancel(TransferQueue* queue, u32 index);
void xferCancelAll(TransferQueue* queue);
// A failed or canceled transfer is queued again, from the start.
void xferRetry(TransferQueue* queue, u32 index);
// Removes the done, failed and canceled transfers.
void xferClearFinished(TransferQueue* queue);
