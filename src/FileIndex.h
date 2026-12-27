#pragma once

// File index: the entries of the directory the UI shows, in a fixed array, sorted. Opening a directory empties the
// array and starts a RemoteFileSource listing; when it finishes, fiUpdate fills the array from it. Opening another
// directory first cancels the listing, so a late result never lands anywhere. dirPath, then the entries' paths, are
// copied into pathText; an entry keeps its path's offset there (fiGetEntryPath). Entries that don't fit in the array or
// in pathText are left out. A failed listing leaves no entries and its error text (valid until the next open).
//
//     static FileIndex fileIndex;                                     // big: keep it off the C stack
//     fiCreate(&fileIndex, &remoteFileSource);
//     fiOpenRoot(&fileIndex, Str32Lit("bucket"));                    // the remote's bucket, or "" for the bucket list
//     fiOpenDir(&fileIndex, Str32Lit("bucket/sub"));
//     fiUpdate(&fileIndex);                                         // every update; 1 while it loads
//     fiSetSort(&fileIndex, FileIndexSortKey_Size, 1);
//
// Directories come first; they have no size or time, so every key sorts them by name. Then files by the sort key, by
// name on ties. Names compare with ASCII letters' case ignored, then by character. The index keeps entries in listing
// order (directories first) until either limit is reached, then sorts those entries. dirEntryCount is the full count.

#include "Base.h"
#include "RemoteFileSource.h"

#define FILE_INDEX_MAX_ENTRY_COUNT 10000
#define FILE_INDEX_PATH_TEXT_SIZE Megabytes(5)

typedef enum FileIndexSortKey
{
    FileIndexSortKey_Name,
    FileIndexSortKey_Size,
    FileIndexSortKey_Modified,
    FileIndexSortKey_Count
} FileIndexSortKey;

typedef struct FileIndexEntry
{
    uptr pathOffset; // NOTE: Bytes from the start of pathText.
    uptr size; // NOTE: Bytes; 0 for a directory.
    i64 modifiedTimeSeconds; // NOTE: Unix time, seconds; 0 for a directory.
    u32 pathLength; // NOTE: Characters. The full path.
    b32 isDir;
    b32 isSelected; // NOTE: The UI's selection; sorting keeps it.
} FileIndexEntry;

typedef struct FileIndex
{
    RemoteFileSource* remote;
    Str32 dirPath; // NOTE: At the start of pathText.
    u32 rootPathLength; // NOTE: Characters. The root is the start of dirPath: the browser goes no higher.
    b32 isLoading;
    Str32 error; // NOTE: The failed listing's error text, else empty.
    b32 hasDirMarker; // NOTE: The loaded directory holds its hidden ".dir".
    FileIndexSortKey sortKey;
    b32 isSortDescending;
    u32 dirEntryCount; // NOTE: Entries the directory has; can exceed entryCount.
    u32 entryCount;
    FileIndexEntry entries[FILE_INDEX_MAX_ENTRY_COUNT];
    FileIndexEntry sortScratchEntries[FILE_INDEX_MAX_ENTRY_COUNT];
    u32 pathTextUsedLength; // NOTE: Characters.
    u32 pathText[FILE_INDEX_PATH_TEXT_SIZE / sizeof(u32)];
} FileIndex;

void fiCreate(FileIndex* index, RemoteFileSource* remote);
void fiOpenRoot(FileIndex* index, Str32 rootPath);
// Stops the listing and empties the index: no remote to list.
void fiClose(FileIndex* index);
// dirPath may point into the index (an entry's path, or a part of dirPath). Logs and keeps the open directory when the
// path doesn't fit in pathText.
void fiOpenDir(FileIndex* index, Str32 dirPath);
// Polls the listing. Returns isLoading: 1 while the listing runs, so the caller keeps updating.
b32 fiUpdate(FileIndex* index);
Str32 fiGetEntryPath(FileIndex* index, FileIndexEntry* entry);
void fiSetSort(FileIndex* index, FileIndexSortKey sortKey, b32 isSortDescending);
