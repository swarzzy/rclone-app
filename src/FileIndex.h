#pragma once

// File index: the entries of the directory the UI shows, in a fixed array, sorted. Opening a directory empties the
// array and starts a RemoteFileSource listing; when it finishes, fiUpdate fills the array from it. Opening another
// directory first cancels the listing, so a late result never lands anywhere. dirPath, then the entries' paths, are
// copied into pathText; an entry keeps its path's offset there (fiGetEntryPath). Entries that don't fit in the array or
// in pathText are left out, as over FILE_INDEX_MAX_ENTRY_COUNT.
//
//     static FileIndex fileIndex;                                     // big: keep it off the C stack
//     fiCreate(&fileIndex, &remoteFileSource, sysGetSeconds());        // opens the root
//     fiOpenDir(&fileIndex, Str32Lit("bucket"), sysGetSeconds());
//     fiUpdate(&fileIndex, sysGetSeconds());                           // every update; 1 while it loads
//     fiSetSort(&fileIndex, FileIndexSortKey_Size, 1);
//
// Directories come first; they have no size or time, so every key sorts them by name. Then files by the sort key, by
// name on ties. Names compare with ASCII letters' case ignored, then by character. A directory with more entries than
// FILE_INDEX_MAX_ENTRY_COUNT keeps the first ones listed (directories, then files in listing order) and sorts only
// those; entryCount < dirEntryCount tells the UI.

#include "Base.h"
#include "Memory.h"
#include "RemoteFileSource.h"

#define FILE_INDEX_MAX_ENTRY_COUNT 10000
#define FILE_INDEX_PATH_TEXT_LENGTH (1 << 20) // NOTE: Characters: about 100 per entry.

typedef enum FileIndexSortKey
{
    FileIndexSortKey_Name,
    FileIndexSortKey_Size,
    FileIndexSortKey_Modified,
    FileIndexSortKey_Count
} FileIndexSortKey;

typedef struct FileIndexEntry
{
    u32 pathOffset; // NOTE: Characters from the start of pathText.
    u32 pathLength; // NOTE: Characters. The full path.
    uptr size; // NOTE: Bytes; 0 for a directory.
    i64 modifiedTime; // NOTE: Unix time, seconds; 0 for a directory.
    b32 isDir;
} FileIndexEntry;

typedef struct FileIndex
{
    RemoteFileSource* remote;
    Str32 dirPath; // NOTE: At the start of pathText.
    b32 isLoading;
    FileIndexSortKey sortKey;
    b32 isSortDescending;
    u32 dirEntryCount; // NOTE: Entries the directory has; can exceed entryCount.
    u32 entryCount;
    FileIndexEntry entries[FILE_INDEX_MAX_ENTRY_COUNT];
    FileIndexEntry sortScratchEntries[FILE_INDEX_MAX_ENTRY_COUNT];
    u32 pathTextUsedLength; // NOTE: Characters.
    u32 pathText[FILE_INDEX_PATH_TEXT_LENGTH];
} FileIndex;

// Opens the root.
void fiCreate(FileIndex* index, RemoteFileSource* remote, f64 nowSeconds);
// dirPath may point into the index (an entry's path, or a part of dirPath). Logs and keeps the open directory when the
// path doesn't fit in pathText.
void fiOpenDir(FileIndex* index, Str32 dirPath, f64 nowSeconds);
// Polls the listing. Returns isLoading: 1 while the listing runs, so the caller keeps updating.
b32 fiUpdate(FileIndex* index, f64 nowSeconds);
Str32 fiGetEntryPath(FileIndex* index, FileIndexEntry* entry);
void fiSetSort(FileIndex* index, FileIndexSortKey sortKey, b32 isSortDescending);
