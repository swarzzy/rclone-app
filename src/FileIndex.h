#pragma once

// File index: the entries of the directory the UI shows, in a fixed array, sorted. Opening a directory fills the array
// at once from the FileCache, with whatever it holds, and starts a RemoteFileSource listing; when the listing finishes,
// fiUpdate puts it in the cache and fills the array again. Opening another directory first cancels the listing, so a
// late result never lands anywhere.
//
//     static FileIndex fileIndex;                                     // big: keep it off the C stack
//     fiCreate(&fileIndex, &fileCache, &remoteFileSource, &frameStack, sysGetSeconds());   // opens the root
//     fiOpenDir(&fileIndex, &frameStack, Str32Lit("bucket"), sysGetSeconds());
//     fiUpdate(&fileIndex, &frameStack, sysGetSeconds());              // every update; 1 while it loads
//     fiSetSort(&fileIndex, FileIndexSortKey_Size, 1);
//
// Directories come first; they have no size or time, so every key sorts them by name. Then files by the sort key, by
// name on ties. Names compare with ASCII letters' case ignored, then by character. A directory with more entries than
// FILE_INDEX_MAX_ENTRY_COUNT keeps the first ones the cache lists (directories, then files in listing order) and sorts
// only those; entryCount < dirEntryCount tells the UI.
//
// TODO: A subdirectory the remote no longer lists stays in the cache, so it still shows.

#include "Base.h"
#include "Memory.h"
#include "FileCache.h"
#include "RemoteFileSource.h"

#define FILE_INDEX_MAX_ENTRY_COUNT 10000
#define FILE_INDEX_TEXT_STACK_SIZE Megabytes(64)

typedef enum FileIndexSortKey
{
    FileIndexSortKey_Name,
    FileIndexSortKey_Size,
    FileIndexSortKey_Modified,
    FileIndexSortKey_Count
} FileIndexSortKey;

typedef struct FileIndexEntry
{
    Str32 path; // NOTE: Full path, in the index's text stack.
    uptr size; // NOTE: Bytes; 0 for a directory.
    i64 modifiedTime; // NOTE: Unix time, seconds; 0 for a directory.
    b32 isDir;
} FileIndexEntry;

typedef struct FileIndex
{
    FileCache* cache;
    RemoteFileSource* remote;
    MemoryStack textStack; // NOTE: dirPath, then the entries' paths.
    MemoryStackMark entriesTextStart;
    Str32 dirPath;
    b32 isLoading;
    FileIndexSortKey sortKey;
    b32 isSortDescending;
    u32 dirEntryCount; // NOTE: Entries the directory has; can exceed entryCount.
    u32 entryCount;
    FileIndexEntry entries[FILE_INDEX_MAX_ENTRY_COUNT];
    FileIndexEntry sortScratchEntries[FILE_INDEX_MAX_ENTRY_COUNT];
} FileIndex;

// Opens the root. Returns 0 when the address space can't be reserved.
b32 fiCreate(FileIndex* index, FileCache* cache, RemoteFileSource* remote, MemoryStack* scratch, f64 nowSeconds);
// dirPath may point into the index (an entry's path, or a part of dirPath). Logs and keeps the open directory when the
// path doesn't fit in scratch. scratch is rewound.
void fiOpenDir(FileIndex* index, MemoryStack* scratch, Str32 dirPath, f64 nowSeconds);
// Polls the listing. Returns isLoading: 1 while the listing runs, so the caller keeps updating. scratch is rewound.
b32 fiUpdate(FileIndex* index, MemoryStack* scratch, f64 nowSeconds);
void fiSetSort(FileIndex* index, FileIndexSortKey sortKey, b32 isSortDescending);
