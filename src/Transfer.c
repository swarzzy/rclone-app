#define MM_SCOPE_NAME "Transfer"

#include "Transfer.h"
#include "Rclone.h"
#include "Strings.h"

#include <string.h>

// NOTE: Copies text onto the stack. 0 when it doesn't fit.
static b32 xferCopyText(MemoryStack* stack, Str32 text, Str32* copy)
{
    Str32 empty = {0};
    *copy = empty;
    if (!text.size)
    {
        return 1;
    }
    copy->data = mmStackPushAligned(stack, text.size * sizeof(u32), _Alignof(u32));
    if (!copy->data)
    {
        return 0;
    }
    memcpy(copy->data, text.data, text.size * sizeof(u32));
    copy->size = text.size;
    return 1;
}

static b32 xferIsSameConnection(const RemoteConnection* left, const RemoteConnection* right)
{
    return str32Equals(left->endpoint, right->endpoint) && str32Equals(left->region, right->region) &&
        str32Equals(left->accessKeyId, right->accessKeyId) && str32Equals(left->secret, right->secret);
}

void xferCreate(TransferQueue* queue, MemoryStack textStack, MemoryStack* scratch)
{
    queue->textStack = textStack;
    queue->textStart = mmStackGetMarkNamed(&queue->textStack, "transfer texts");
    queue->scratch = scratch;
    queue->lastConnection = 0;
    queue->lastPollTime = 0.0;
    queue->transferCount = 0;
}

b32 xferAdd(TransferQueue* queue, const RemoteConnection* connection, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size)
{
    if (queue->transferCount == XFER_MAX_TRANSFER_COUNT)
    {
        return 0;
    }
    MemoryStack* stack = &queue->textStack;
    MemoryStackMark mark = mmStackGetMark(stack);
    if (!queue->lastConnection || !xferIsSameConnection(queue->lastConnection, connection))
    {
        RemoteConnection* copy = mmStackPushAligned(stack, sizeof(RemoteConnection), _Alignof(RemoteConnection));
        b32 isCopied = copy && xferCopyText(stack, connection->endpoint, &copy->endpoint) &&
            xferCopyText(stack, connection->region, &copy->region) &&
            xferCopyText(stack, connection->accessKeyId, &copy->accessKeyId) &&
            xferCopyText(stack, connection->secret, &copy->secret);
        if (!isCopied)
        {
            mmStackRewind(stack, mark);
            return 0;
        }
        queue->lastConnection = copy;
    }
    Transfer transfer =
    {
        .direction = direction,
        .state = TransferState_Queued,
        .connection = queue->lastConnection,
        .size = size,
    };
    // NOTE: A failure rewinds only the paths: lastConnection may be the copy just made.
    MemoryStackMark pathMark = mmStackGetMark(stack);
    if (!xferCopyText(stack, remotePath, &transfer.remotePath) || !xferCopyText(stack, localPath, &transfer.localPath))
    {
        mmStackRewind(stack, pathMark);
        return 0;
    }
    queue->transfers[queue->transferCount] = transfer;
    queue->transferCount += 1;
    return 1;
}

// NOTE: A failed job keeps rclone's error on the text stack; anything else the call pushed there goes.
static void xferFinishJobCall(TransferQueue* queue, MemoryStackMark textMark, Transfer* transfer, RcloneCopyJob* job)
{
    if (!job->finished)
    {
        mmStackRewind(&queue->textStack, textMark);
        transfer->jobId = job->id;
        transfer->bytesDone = job->bytesDone > 0 ? (uptr)job->bytesDone : 0;
        if (transfer->bytesDone > transfer->size)
        {
            transfer->bytesDone = transfer->size;
        }
        return;
    }
    transfer->jobId = 0;
    if (job->error.size)
    {
        transfer->state = TransferState_Failed;
        transfer->error = job->error;
    }
    else
    {
        mmStackRewind(&queue->textStack, textMark);
        transfer->state = TransferState_Done;
        transfer->bytesDone = transfer->size;
    }
}

static void xferStart(TransferQueue* queue, Transfer* transfer)
{
    const RemoteConnection* connection = transfer->connection;
    RcloneS3Remote s3 =
    {
        .endpoint = connection->endpoint,
        .region = connection->region,
        .accessKeyId = connection->accessKeyId,
        .secretAccessKey = connection->secret,
    };
    MemoryStackMark textMark = mmStackGetMark(&queue->textStack);
    RcloneCopyJob job = {0};
    if (transfer->direction == TransferDirection_Download)
    {
        rcDownloadStart(queue->scratch, &queue->textStack, &s3, transfer->remotePath, transfer->localPath, &job);
    }
    else
    {
        rcUploadStart(queue->scratch, &queue->textStack, &s3, transfer->localPath, transfer->remotePath, &job);
    }
    transfer->state = TransferState_Running;
    xferFinishJobCall(queue, textMark, transfer, &job);
}

TransferUpdateResult xferUpdate(TransferQueue* queue, f64 now)
{
    TransferUpdateResult result = {0};
    b32 shouldPoll = now - queue->lastPollTime >= XFER_POLL_INTERVAL;
    if (shouldPoll)
    {
        queue->lastPollTime = now;
    }
    u32 runningCount = 0;
    b32 didUploadFinish = 0;
    for (u32 i = 0; i < queue->transferCount; i += 1)
    {
        Transfer* transfer = &queue->transfers[i];
        if (transfer->state != TransferState_Running)
        {
            continue;
        }
        if (shouldPoll)
        {
            MemoryStackMark textMark = mmStackGetMark(&queue->textStack);
            RcloneCopyJob job = {.id = transfer->jobId};
            rcCopyPoll(queue->scratch, &queue->textStack, &job);
            xferFinishJobCall(queue, textMark, transfer, &job);
            didUploadFinish |= transfer->direction == TransferDirection_Upload && transfer->state == TransferState_Done;
        }
        runningCount += transfer->state == TransferState_Running;
    }
    b32 isUploadActive = 0;
    for (u32 i = 0; i < queue->transferCount; i += 1)
    {
        Transfer* transfer = &queue->transfers[i];
        if (transfer->state == TransferState_Queued && runningCount < XFER_MAX_RUNNING_COUNT)
        {
            xferStart(queue, transfer);
            runningCount += transfer->state == TransferState_Running;
        }
        b32 isWaiting = transfer->state == TransferState_Queued || transfer->state == TransferState_Running;
        result.isActive |= isWaiting;
        isUploadActive |= isWaiting && transfer->direction == TransferDirection_Upload;
    }
    result.didUploadsFinish = didUploadFinish && !isUploadActive;
    return result;
}

void xferCancel(TransferQueue* queue, u32 index)
{
    Transfer* transfer = &queue->transfers[index];
    if (transfer->state == TransferState_Running)
    {
        rcJobStop(queue->scratch, transfer->jobId);
        transfer->jobId = 0;
    }
    if (transfer->state == TransferState_Running || transfer->state == TransferState_Queued)
    {
        transfer->state = TransferState_Canceled;
    }
}

void xferCancelAll(TransferQueue* queue)
{
    for (u32 i = 0; i < queue->transferCount; i += 1)
    {
        xferCancel(queue, i);
    }
}

void xferRetry(TransferQueue* queue, u32 index)
{
    Transfer* transfer = &queue->transfers[index];
    if (transfer->state == TransferState_Failed || transfer->state == TransferState_Canceled)
    {
        Str32 noError = {0};
        transfer->state = TransferState_Queued;
        transfer->bytesDone = 0;
        transfer->error = noError;
    }
}

void xferClearFinished(TransferQueue* queue)
{
    u32 keptCount = 0;
    for (u32 i = 0; i < queue->transferCount; i += 1)
    {
        Transfer* transfer = &queue->transfers[i];
        if (transfer->state == TransferState_Queued || transfer->state == TransferState_Running)
        {
            queue->transfers[keptCount] = *transfer;
            keptCount += 1;
        }
    }
    queue->transferCount = keptCount;
    if (!keptCount)
    {
        mmStackRewind(&queue->textStack, queue->textStart);
        queue->lastConnection = 0;
    }
}

#undef MM_SCOPE_NAME
