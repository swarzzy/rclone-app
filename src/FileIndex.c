#include "FileIndex.h"
#include "Platform.h"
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
    if (!!leftEntry->isDir != !!rightEntry->isDir)
    {
        return leftEntry->isDir ? -1 : 1;
    }

    i32 order = 0;
    if (index->sortKey == FileIndexSortKey_Size && leftEntry->size != rightEntry->size)
    {
        order = leftEntry->size < rightEntry->size ? -1 : 1;
    }
    else if (index->sortKey == FileIndexSortKey_Modified && leftEntry->modifiedTimeSeconds != rightEntry->modifiedTimeSeconds)
    {
        order = leftEntry->modifiedTimeSeconds < rightEntry->modifiedTimeSeconds ? -1 : 1;
    }

    if (!order)
    {
        Str32 leftPath = fiGetEntryPath(index, leftEntry);
        Str32 rightPath = fiGetEntryPath(index, rightEntry);
        order = fiCompareNames(leftPath, rightPath);
    }

    return index->isSortDescending ? -order : order;
}

// NOTE: Bottom-up merge sort: runs of 1, 2, 4, ... merged back and forth between entries and sortScratchEntries.
static void fiSortEntries(FileIndex* index)
{
    FileIndexEntry* sourceEntries = index->entries;
    FileIndexEntry* targetEntries = index->sortScratchEntries;
    u32 entryCount = index->entryCount;
    for (u32 runLength = 1; runLength < entryCount; runLength *= 2)
    {
        for (u32 runStart = 0; runStart < entryCount; runStart += 2 * runLength)
        {
            u32 rightRunStart = runStart + runLength < entryCount ? runStart + runLength : entryCount;
            u32 rightRunEnd = runStart + 2 * runLength < entryCount ? runStart + 2 * runLength : entryCount;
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
        memcpy(index->entries, sourceEntries, entryCount * sizeof(FileIndexEntry));
    }
}

// NOTE: Returns 0 when the array or pathText is full.
static b32 fiAddEntry(FileIndex* index, Str32 path, uptr size, i64 modifiedTimeSeconds, b32 isDir)
{
    b32 hasPathTextRoom = path.size <= ArrayCount(index->pathText) - index->pathTextUsedLength;
    if (index->entryCount == FILE_INDEX_MAX_ENTRY_COUNT || !hasPathTextRoom)
    {
        return 0;
    }

    FileIndexEntry* entry = &index->entries[index->entryCount];
    entry->pathOffset = index->pathTextUsedLength * sizeof(u32);
    entry->pathLength = (u32)path.size;

    if (path.size)
    {
        memcpy(index->pathText + index->pathTextUsedLength, path.data, path.size * sizeof(u32));
    }

    index->pathTextUsedLength += entry->pathLength;
    entry->size = size;
    entry->modifiedTimeSeconds = modifiedTimeSeconds;
    entry->isDir = isDir;
    entry->isSelected = 0;
    index->entryCount += 1;
    return 1;
}

void fiCreate(FileIndex* index, RemoteFileSource* remote)
{
    index->remote = remote;
}

void fiOpenRoot(FileIndex* index, Str32 rootPath)
{
    fiOpenDir(index, rootPath);
    index->rootPathLength = (u32)index->dirPath.size;
}

void fiClose(FileIndex* index)
{
    remoteCancelListDir(index->remote);
    index->dirPath.size = 0;
    index->rootPathLength = 0;
    index->pathTextUsedLength = 0;
    index->entryCount = 0;
    index->dirEntryCount = 0;
    index->isLoading = 0;
    Str32 noError = {0};
    index->error = noError;
}

Str32 fiGetEntryPath(FileIndex* index, FileIndexEntry* entry)
{
    Str32 path = {0};
    path.data = index->pathText + entry->pathOffset / sizeof(u32);
    path.size = entry->pathLength;
    return path;
}

void fiOpenDir(FileIndex* index, Str32 dirPath)
{
    if (dirPath.size > ArrayCount(index->pathText))
    {
        LogError("can't open a directory: its path doesn't fit in the file index");
        return;
    }

    // NOTE: memmove: dirPath may lie in pathText, where it goes.
    if (dirPath.size)
    {
        memmove(index->pathText, dirPath.data, dirPath.size * sizeof(u32));
    }

    index->dirPath.data = index->pathText;
    index->dirPath.size = dirPath.size;
    index->pathTextUsedLength = (u32)dirPath.size;

    remoteStartListDir(index->remote, index->dirPath);

    index->entryCount = 0;
    index->dirEntryCount = 0;
    index->hasDirMarker = 0;
    index->isLoading = 1;
    Str32 noError = {0};
    index->error = noError;
}

b32 fiUpdate(FileIndex* index)
{
    if (!index->isLoading)
    {
        return 0;
    }
    RemoteListDirResult result = remotePollListDir(index->remote);
    if (!result.isFinished)
    {
        return 1;
    }

    index->isLoading = 0;
    if (result.error.size)
    {
        index->error = result.error;
        LogError("can't list %s: %s", utf8Text(index->dirPath).data, utf8Text(result.error).data);
        return 0;
    }

    RemoteListing* listing = &result.listing;
    index->hasDirMarker = listing->hasDirMarker;
    index->dirEntryCount = listing->childDirCount + listing->fileCount;

    b32 hasRoom = 1;
    for (u32 i = 0; hasRoom && i < listing->childDirCount; i += 1)
    {
        hasRoom = fiAddEntry(index, listing->childDirNames[i], 0, 0, 1);
    }
    for (u32 i = 0; hasRoom && i < listing->fileCount; i += 1)
    {
        RemoteFile* file = &listing->files[i];
        hasRoom = fiAddEntry(index, file->key, file->size, file->modifiedTimeSeconds, 0);
    }

    fiSortEntries(index);
    return 0;
}

void fiSetSort(FileIndex* index, FileIndexSortKey sortKey, b32 isSortDescending)
{
    index->sortKey = sortKey;
    index->isSortDescending = isSortDescending;
    fiSortEntries(index);
}
