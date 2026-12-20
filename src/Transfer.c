#define MM_SCOPE_NAME "Transfer"

#include "Transfer.h"
#include "Rclone.h"
#include "Json.h"
#include "Strings.h"
#include "Utf8.h"
#include <stb/stb_sprintf.h>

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

static TransferEntry* xferAppend(TransferQueue* queue, TransferChain* chain, TransferEntry values, Str32 remotePath, Str32 localPath)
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

static void xferRemove(TransferQueue* queue, TransferChain* chain, u8* block, TransferEntry* entry)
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

static void xferPushHistory(TransferHistory* history, TransferRow row, uptr offset)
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

TransferRow xferGetHistoryRow(TransferHistory* history, u32 index)
{
    Assert(index < history->entryCount);
    u32 slot = (history->nextSlot + history->capacity - 1 - index) % history->capacity;
    return history->slots[slot].row;
}

typedef struct PendingSource
{
    Str32 remoteName;
    i64 modifiedTime;
} PendingSource;

static b32 xferWriteLine(MemoryStack* scratch, SysFile* file, TransferRow row, PendingSource source)
{
    Str32 fields[] = {row.remotePath, row.localPath, source.remoteName.size ? source.remoteName : row.error};
    Str8 texts[ArrayCount(fields)];
    uptr size = 256; // NOTE: Keys, punctuation, direction, state and two decimal counts.
    for (u32 i = 0; i < ArrayCount(fields); i += 1)
    {
        texts[i] = utf8FromStr32(scratch, fields[i]);
        if (fields[i].size && !texts[i].data)
        {
            return 0;
        }
        size += JSON_ESCAPED_MAX * texts[i].size;
    }

    char* line = mmStackPush(scratch, size);
    if (!line)
    {
        return 0;
    }
    const char* direction = row.direction == TransferDirection_Upload ? "upload" : "download";
    char* at = line;
    *at++ = '{';
    if (source.remoteName.size)
    {
        at += stbsp_snprintf(at, (i32)(line + size - at), "\"state\":\"PEND\",\"remoteName\":\"");
        at = jsonEscape(at, texts[2].data, texts[2].size);
        at += stbsp_snprintf(at, (i32)(line + size - at), "\",\"mtime\":%lld,", (long long)source.modifiedTime);
    }
    at += stbsp_snprintf(at, (i32)(line + size - at), "\"direction\":\"%s\",\"remote\":\"", direction);
    at = jsonEscape(at, texts[0].data, texts[0].size);
    at += stbsp_snprintf(at, (i32)(line + size - at), "\",\"local\":\"");
    at = jsonEscape(at, texts[1].data, texts[1].size);
    at += stbsp_snprintf(at, (i32)(line + size - at), "\",\"size\":%llu", (unsigned long long)row.size);
    if (row.state == TransferState_Failed || row.state == TransferState_Canceled)
    {
        const char* state = row.state == TransferState_Canceled ? "canceled" : "failed";
        at += stbsp_snprintf(at, (i32)(line + size - at), ",\"state\":\"%s\",\"bytesDone\":%llu,\"error\":\"",
            state, (unsigned long long)row.bytesDone);
        at = jsonEscape(at, texts[2].data, texts[2].size);
        *at++ = '"';
    }
    *at++ = '}';
    *at++ = '\n';

    Str8 bytes =
    {
        .data = (u8*)line,
        .size = (uptr)(at - line),
    };
    return sysAppendFile(file, bytes);
}

static void xferRecord(TransferQueue* queue, TransferRow row)
{
    TransferHistory* history = row.state == TransferState_Done ? &queue->done : &queue->failed;
    uptr offset = history->file.size;
    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "history line");
    PendingSource source = {0};
    if (!history->hasFileError && !xferWriteLine(scratch, &history->file, row, source))
    {
        history->hasFileError = 1;
    }
    mmStackRewind(scratch, mark);
    xferPushHistory(history, row, offset);
}

static b32 xferSetState(TransferQueue* queue, uptr offset, TransferState state)
{
    Str8 value = Str8Lit("FAIL");
    if (state == TransferState_Done)
    {
        value = Str8Lit("DONE");
    }
    else if (state == TransferState_Canceled)
    {
        value = Str8Lit("CANC");
    }
    return sysWriteAt(queue->pendingFile, offset + 10, value) && sysFlushFile(queue->pendingFile);
}

static void xferFinish(TransferQueue* queue, TransferRow row, uptr offset)
{
    xferRecord(queue, row);
    TransferHistory* history = row.state == TransferState_Done ? &queue->done : &queue->failed;
    if (history->hasFileError || !xferSetState(queue, offset, row.state))
    {
        queue->hasPendingFileError = 1;
    }
}

static b32 xferParseLine(MemoryStack* scratch, Str8 line, b32 isFailed, TransferRow* row, PendingSource* source)
{
    JsonReader json =
    {
        .at = line.data,
        .end = line.data + line.size,
    };
    Str32 direction = {0};
    Str32 state = {0};
    i64 size = -1;
    i64 bytesDone = 0;
    b32 hasErrorField = 0;
    Str8 key;
    while (jsonNextMember(&json, &key))
    {
        if (jsonKeyIs(key, "direction"))
        {
            direction = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "remote"))
        {
            row->remotePath = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "local"))
        {
            row->localPath = jsonString(scratch, &json);
        }
        else if (jsonKeyIs(key, "size"))
        {
            size = jsonInteger(&json);
        }
        else if (source && jsonKeyIs(key, "remoteName"))
        {
            source->remoteName = jsonString(scratch, &json);
        }
        else if (source && jsonKeyIs(key, "mtime"))
        {
            source->modifiedTime = jsonInteger(&json);
        }
        else if (isFailed && jsonKeyIs(key, "state"))
        {
            state = jsonString(scratch, &json);
        }
        else if (isFailed && jsonKeyIs(key, "bytesDone"))
        {
            bytesDone = jsonInteger(&json);
        }
        else if (isFailed && jsonKeyIs(key, "error"))
        {
            row->error = jsonString(scratch, &json);
            hasErrorField = 1;
        }
        else
        {
            jsonSkipValue(&json);
        }
    }
    jsonPeek(&json);
    if (json.failed || json.at != json.end || !row->remotePath.size || !row->localPath.size ||
        size < 0 || bytesDone < 0 || bytesDone > size)
    {
        return 0;
    }

    b32 isUpload = str32Equals(direction, Str32Lit("upload"));
    if (!isUpload && !str32Equals(direction, Str32Lit("download")))
    {
        return 0;
    }
    row->direction = isUpload ? TransferDirection_Upload : TransferDirection_Download;
    row->size = (uptr)size;
    row->bytesDone = isFailed ? (uptr)bytesDone : row->size;
    row->state = TransferState_Done;
    if (isFailed)
    {
        b32 isCanceled = str32Equals(state, Str32Lit("canceled"));
        if (!hasErrorField || (!isCanceled && !str32Equals(state, Str32Lit("failed"))))
        {
            return 0;
        }
        row->state = isCanceled ? TransferState_Canceled : TransferState_Failed;
    }
    return 1;
}

static b32 xferFindWindow(TransferHistory* history, u8* chunk, uptr chunkSize)
{
    SysFile* file = &history->file;
    uptr end = file->size;
    u32 newlineCount = 0;
    while (end)
    {
        uptr size = end < chunkSize ? end : chunkSize;
        end -= size;
        if (!sysReadAt(*file, end, chunk, size))
        {
            return 0;
        }
        for (uptr i = size; i; i -= 1)
        {
            if (chunk[i - 1] != '\n')
            {
                continue;
            }
            uptr offset = end + i;
            if (!newlineCount && offset < file->size && !sysTruncateFile(file, offset))
            {
                return 0;
            }
            newlineCount += 1;
            if (newlineCount > history->capacity)
            {
                history->windowOffset = offset;
                return 1;
            }
        }
    }
    history->windowOffset = 0;
    return newlineCount || !file->size || sysTruncateFile(file, 0);
}

static void xferResetHistory(TransferHistory* history)
{
    history->entryCount = 0;
    history->nextSlot = 0;
    history->windowOffset = 0;
    history->size = 0;
    history->bytesDone = 0;
}

static b32 xferLoadHistory(TransferQueue* queue, TransferHistory* history, uptr chunkSize)
{
    xferResetHistory(history);
    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "history window");
    u8* chunk = mmStackPush(scratch, chunkSize);
    b32 ok = history->file.handle && chunk && xferFindWindow(history, chunk, chunkSize);

    uptr start = history->windowOffset;
    uptr size = history->file.size - start;
    if (ok && size)
    {
        u8* data = mmStackPush(scratch, size);
        ok = data && sysReadAt(history->file, start, data, size);
        uptr lineStart = 0;
        for (uptr i = 0; ok && i < size; i += 1)
        {
            if (data[i] == '\n')
            {
                Str8 line =
                {
                    .data = data + lineStart,
                    .size = i - lineStart,
                };
                MemoryStackMark lineMark = mmStackGetMarkNamed(scratch, "history text");
                TransferRow row = {0};
                if (xferParseLine(scratch, line, history->errors != 0, &row, 0))
                {
                    row.transferId = queue->nextTransferId;
        queue->nextTransferId += 1;
                    xferPushHistory(history, row, start + lineStart);
                }
                mmStackRewind(scratch, lineMark);
                lineStart = i + 1;
            }
        }
    }
    mmStackRewind(scratch, mark);
    return ok;
}

static b32 xferCreateHistory(TransferQueue* queue, TransferHistory* history, MemoryStack* permanent, Str8 path, u32 capacity)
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
    history->file = sysOpenFile(queue->scratch.first, path);
    history->hasFileError = !xferLoadHistory(queue, history, Kilobytes(64));
    return 1;
}

b32 xferCreate(TransferQueue* queue, BlockAllocator* blocks, Scratch scratch, MemoryStack* permanent, Str8 pendingPath, Str8 donePath, Str8 failedPath)
{
    Assert(blocks->blockSize == XFER_BLOCK_SIZE);
    queue->pendingFile = sysOpenFile(scratch.first, pendingPath);
    queue->hasPendingFileError = 0;
    if (!queue->pendingFile.handle)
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
    return xferCreateHistory(queue, &queue->done, permanent, donePath, XFER_DONE_SLOT_COUNT) &&
        xferCreateHistory(queue, &queue->failed, permanent, failedPath, XFER_FAILED_SLOT_COUNT);
}

static TransferEntry* xferEnqueue(TransferQueue* queue, TransferRow row, uptr offset)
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

b32 xferAdd(TransferQueue* queue, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size)
{
    if (!queue->remoteName.size || queue->hasPendingFileError || remotePath.size + localPath.size > XFER_MAX_TEXT_LENGTH)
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
    uptr offset = queue->pendingFile.size;
    TransferEntry* entry = xferEnqueue(queue, row, offset);
    if (!entry)
    {
        return 0;
    }

    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "pending line");
    PendingSource source =
    {
        .remoteName = queue->remoteName,
    };
    if (direction == TransferDirection_Upload)
    {
        SysFileInfo info = sysGetFileInfo(scratch, utf8FromStr32(scratch, localPath));
        source.modifiedTime = (i64)info.modifiedTime;
    }
    b32 ok = xferWriteLine(scratch, &queue->pendingFile, row, source) && sysFlushFile(queue->pendingFile);
    mmStackRewind(scratch, mark);
    if (!ok)
    {
        xferRemove(queue, &queue->pending, queue->pending.lastBlock, entry);
        sysTruncateFile(&queue->pendingFile, offset);
        queue->hasPendingFileError = 1;
    }
    return ok;
}

static b32 xferRestoreLine(TransferQueue* queue, Str8 line, uptr offset, Str32* names, u32 nameCount, u32* selected)
{
    Str8 prefix = Str8Lit("{\"state\":\"PEND\"");
    if (line.size < prefix.size || memcmp(line.data, prefix.data, prefix.size))
    {
        return 1;
    }

    MemoryStack* scratch = queue->scratch.first;
    PendingSource source =
    {
        .modifiedTime = -1,
    };
    TransferRow row = {0};
    if (!xferParseLine(scratch, line, 0, &row, &source) || !source.remoteName.size ||
        (row.direction == TransferDirection_Upload && source.modifiedTime < 0) ||
        row.remotePath.size + row.localPath.size > XFER_MAX_TEXT_LENGTH)
    {
        return 1;
    }

    u32 index = 0;
    while (index < nameCount && !str32Equals(names[index], source.remoteName))
    {
        index += 1;
    }
    if (index == nameCount)
    {
        row.error = Str32Lit("Remote missing");
    }
    else if (row.direction == TransferDirection_Upload)
    {
        SysFileInfo info = sysGetFileInfo(scratch, utf8FromStr32(scratch, row.localPath));
        if (!info.doesExist || info.size != row.size || info.modifiedTime != (u64)source.modifiedTime)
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

b32 xferLoadPending(TransferQueue* queue, Str32* names, u32 nameCount, u32* selected)
{
    SysFile* file = &queue->pendingFile;
    MemoryStack* scratch = queue->scratch.first;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "pending scan");
    uptr chunkSize = Kilobytes(64);
    u8* chunk = mmStackPush(scratch, chunkSize);
    // NOTE: Even a control character expands to at most six bytes. Skip longer malformed lines.
    uptr capacity = XFER_MAX_TEXT_LENGTH * JSON_ESCAPED_MAX + Kilobytes(2);
    u8* data = mmStackPush(scratch, capacity);
    b32 ok = chunk && data;
    uptr start = 0;
    for (uptr at = 0; ok && at < file->size; at += chunkSize)
    {
        uptr size = file->size - at;
        if (size > chunkSize)
        {
            size = chunkSize;
        }
        ok = sysReadAt(*file, at, chunk, size);
        for (uptr i = 0; ok && i < size; i += 1)
        {
            uptr length = at + i - start;
            if (chunk[i] == '\n')
            {
                if (length <= capacity)
                {
                    Str8 line =
                    {
                        .data = data,
                        .size = length,
                    };
                    MemoryStackMark lineMark = mmStackGetMarkNamed(scratch, "pending entry");
                    ok = xferRestoreLine(queue, line, start, names, nameCount, selected);
                    mmStackRewind(scratch, lineMark);
                }
                start = at + i + 1;
            }
            else if (length < capacity)
            {
                data[length] = chunk[i];
            }
        }
    }
    mmStackRewind(scratch, mark);

    uptr keep = queue->pending.entryCount ? start : 0;
    return ok && (keep == file->size || sysTruncateFile(file, keep));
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
    return result;
}

void xferGetBytes(TransferQueue* queue, uptr* bytesDone, uptr* size)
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

u32 xferGetRowCount(TransferQueue* queue)
{
    return queue->runningCount + queue->pending.entryCount;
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

void xferCancel(TransferQueue* queue, const TransferRow* row)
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

void xferClearFinished(TransferQueue* queue)
{
    TransferHistory* histories[] = {&queue->done, &queue->failed};
    for (u32 i = 0; i < ArrayCount(histories); i += 1)
    {
        TransferHistory* history = histories[i];
        history->hasFileError = !sysTruncateFile(&history->file, 0);
        if (!history->hasFileError)
        {
            xferResetHistory(history);
        }
    }
}

#undef MM_SCOPE_NAME
