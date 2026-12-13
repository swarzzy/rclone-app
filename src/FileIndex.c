#include "FileIndex.h"
#include "Platform.h"
#include "Strings.h"
#include "Utf8.h"

#include <string.h>

// NOTE: ASCII letters' case ignored, then by character for ties, so "B" and "b" keep a fixed order.
static i32 fiCompareNames(Str32 leftName, Str32 rightName)
{
    uptr commonLength = leftName.size < rightName.size ? leftName.size : rightName.size;
    for (uptr i = 0; i < commonLength; i += 1)
    {
        u32 leftCharacter = leftName.data[i];
        u32 rightCharacter = rightName.data[i];
        u32 leftFoldedCharacter = leftCharacter >= 'A' && leftCharacter <= 'Z' ? leftCharacter + ('a' - 'A') : leftCharacter;
        u32 rightFoldedCharacter = rightCharacter >= 'A' && rightCharacter <= 'Z' ? rightCharacter + ('a' - 'A') : rightCharacter;
        if (leftFoldedCharacter != rightFoldedCharacter)
        {
            return leftFoldedCharacter < rightFoldedCharacter ? -1 : 1;
        }
    }
    if (leftName.size != rightName.size)
    {
        return leftName.size < rightName.size ? -1 : 1;
    }
    for (uptr i = 0; i < commonLength; i += 1)
    {
        if (leftName.data[i] != rightName.data[i])
        {
            return leftName.data[i] < rightName.data[i] ? -1 : 1;
        }
    }
    return 0;
}

// NOTE: Entries share the directory's path, so comparing full paths compares names.
static i32 fiCompareEntries(FileIndex* index, FileIndexEntry* leftEntry, FileIndexEntry* rightEntry)
{
    if (leftEntry->isDir != rightEntry->isDir)
    {
        return leftEntry->isDir ? -1 : 1;
    }
    i32 order = 0;
    if (index->sortKey == FileIndexSortKey_Size && leftEntry->size != rightEntry->size)
    {
        order = leftEntry->size < rightEntry->size ? -1 : 1;
    }
    else if (index->sortKey == FileIndexSortKey_Modified && leftEntry->modifiedTime != rightEntry->modifiedTime)
    {
        order = leftEntry->modifiedTime < rightEntry->modifiedTime ? -1 : 1;
    }
    if (!order)
    {
        order = fiCompareNames(leftEntry->path, rightEntry->path);
    }
    return index->isSortDescending ? -order : order;
}

// NOTE: Bottom-up merge sort: runs of 1, 2, 4, ... merged back and forth between entries and sortScratchEntries.
static void fiSortEntries(FileIndex* index)
{
    FileIndexEntry* sourceEntries = index->entries;
    FileIndexEntry* targetEntries = index->sortScratchEntries;
    u32 count = index->entryCount;
    for (u32 runLength = 1; runLength < count; runLength *= 2)
    {
        for (u32 runStart = 0; runStart < count; runStart += 2 * runLength)
        {
            u32 rightRunStart = runStart + runLength < count ? runStart + runLength : count;
            u32 rightRunEnd = runStart + 2 * runLength < count ? runStart + 2 * runLength : count;
            u32 leftIndex = runStart;
            u32 rightIndex = rightRunStart;
            for (u32 targetIndex = runStart; targetIndex < rightRunEnd; targetIndex += 1)
            {
                b32 hasLeftRunEntries = leftIndex < rightRunStart;
                b32 hasRightRunEntries = rightIndex < rightRunEnd;
                b32 shouldTakeLeft = hasLeftRunEntries &&
                    (!hasRightRunEntries || fiCompareEntries(index, &sourceEntries[leftIndex], &sourceEntries[rightIndex]) <= 0);
                if (shouldTakeLeft)
                {
                    targetEntries[targetIndex] = sourceEntries[leftIndex];
                    leftIndex += 1;
                }
                else
                {
                    targetEntries[targetIndex] = sourceEntries[rightIndex];
                    rightIndex += 1;
                }
            }
        }
        FileIndexEntry* mergedEntries = targetEntries;
        targetEntries = sourceEntries;
        sourceEntries = mergedEntries;
    }
    if (sourceEntries != index->entries)
    {
        memcpy(index->entries, sourceEntries, count * sizeof(FileIndexEntry));
    }
}

// NOTE: Returns 0 when the array or the text stack is full.
static b32 fiAddEntry(FileIndex* index, Str32 path, uptr size, i64 modifiedTime, b32 isDir)
{
    if (index->entryCount == FILE_INDEX_MAX_ENTRY_COUNT)
    {
        return 0;
    }
    FileIndexEntry* entry = &index->entries[index->entryCount];
    entry->path = str32Copy(&index->textStack, path);
    if (entry->path.size != path.size)
    {
        return 0;
    }
    entry->size = size;
    entry->modifiedTime = modifiedTime;
    entry->isDir = isDir;
    index->entryCount += 1;
    return 1;
}

static void fiLoadFromCache(FileIndex* index, MemoryStack* scratch)
{
    mmStackRewind(&index->textStack, index->entriesTextStart);
    index->entryCount = 0;
    MemoryStackMark scratchStart = mmStackGetMark(scratch);
    FileCacheListing listing = fcacheListDir(index->cache, scratch, index->dirPath);
    index->dirEntryCount = listing.childDirCount + listing.fileCount;
    b32 hasRoom = 1;
    for (u32 i = 0; hasRoom && i < listing.childDirCount; i += 1)
    {
        hasRoom = fiAddEntry(index, listing.childDirNames[i], 0, 0, 1);
    }
    for (u32 i = 0; hasRoom && i < listing.fileCount; i += 1)
    {
        FileCacheFile* file = &listing.files[i];
        hasRoom = fiAddEntry(index, file->key, file->size, file->modifiedTime, 0);
    }
    mmStackRewind(scratch, scratchStart);
    fiSortEntries(index);
}

b32 fiCreate(FileIndex* index, FileCache* cache, RemoteFileSource* remote, MemoryStack* scratch, f64 nowSeconds)
{
    index->cache = cache;
    index->remote = remote;
    index->textStack = mmStackReserve(FILE_INDEX_TEXT_STACK_SIZE);
    if (!index->textStack.memory)
    {
        return 0;
    }
    fiOpenDir(index, scratch, Str32Lit(""), nowSeconds);
    return 1;
}

void fiOpenDir(FileIndex* index, MemoryStack* scratch, Str32 dirPath, f64 nowSeconds)
{
    // NOTE: dirPath may point into the text stack, which the rewind frees: copy it to scratch first.
    MemoryStackMark scratchStart = mmStackGetMark(scratch);
    Str32 dirPathCopy = str32Copy(scratch, dirPath);
    if (dirPathCopy.size != dirPath.size)
    {
        mmStackRewind(scratch, scratchStart);
        LogError("can't open a directory: its path doesn't fit in memory");
        return;
    }
    remoteCancelListDir(index->remote);
    MemoryStackMark textStackStart = {0};
    mmStackRewind(&index->textStack, textStackStart);
    // NOTE: Can't fail: the text stack, just emptied, reserves far more than one path.
    index->dirPath = str32Copy(&index->textStack, dirPathCopy);
    mmStackRewind(scratch, scratchStart);
    index->entriesTextStart = mmStackGetMark(&index->textStack);
    fiLoadFromCache(index, scratch);
    remoteStartListDir(index->remote, index->dirPath, nowSeconds);
    index->isLoading = 1;
}

b32 fiUpdate(FileIndex* index, MemoryStack* scratch, f64 nowSeconds)
{
    if (!index->isLoading)
    {
        return 0;
    }
    RemoteListDirResult result = remotePollListDir(index->remote, nowSeconds);
    if (!result.isFinished)
    {
        return 1;
    }
    index->isLoading = 0;
    if (result.hasFailed)
    {
        LogError("can't list %s", utf8Text(index->dirPath).data);
        return 0;
    }
    FileCacheListing* listing = &result.listing;
    b32 wasCached = fcacheAddDir(index->cache, index->dirPath, listing->files, listing->fileCount);
    // NOTE: An empty directory makes the subdirectory exist in the cache; one listed before keeps its files.
    for (u32 i = 0; i < listing->childDirCount; i += 1)
    {
        if (!fcacheHasDir(index->cache, listing->childDirNames[i]))
        {
            wasCached = fcacheAddDir(index->cache, listing->childDirNames[i], 0, 0) && wasCached;
        }
    }
    if (!wasCached)
    {
        LogError("can't put the listing of %s in the file cache", utf8Text(index->dirPath).data);
    }
    fiLoadFromCache(index, scratch);
    return 0;
}

void fiSetSort(FileIndex* index, FileIndexSortKey sortKey, b32 isSortDescending)
{
    index->sortKey = sortKey;
    index->isSortDescending = isSortDescending;
    fiSortEntries(index);
}
