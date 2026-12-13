#pragma once

// File cache: the app's cache of remote listings. One directory is a chain of blocks from a BlockAllocator, never
// sharing a block with another directory. Every block holds its directory's name (full path), then its files: key (full path),
// size, modified time. Directories are not entries; a directory exists when it was added, and its subdirectories are
// the added directories one level below it.
//
//     FileCache fileCache = fcacheCreate(systemInfo->pageSize);
//     fcacheAddDir(&fileCache, Str32Lit("bucket/sub"), files, fileCount);   // replaces bucket/sub if it was added before
//     FileCacheListing listing = fcacheListDir(&fileCache, &frameStack, Str32Lit("bucket"));
//
// A directory's name is its full path. Paths have no leading or trailing '/'; the root is "". Lookups walk every
// directory (stage 1: no hash yet).

#include "Base.h"
#include "Memory.h"

typedef struct FileCacheFile
{
    Str32 key; // NOTE: Full path, starting with the directory's path.
    uptr size; // NOTE: Bytes.
    i64 modifiedTime; // NOTE: Unix time, seconds.
} FileCacheFile;

typedef struct FileCacheBlock FileCacheBlock;

typedef struct FileCache
{
    BlockAllocator blockAllocator;
    FileCacheBlock* firstBlock;
} FileCache;

typedef struct FileCacheListing
{
    Str32* childDirNames; // NOTE: Full paths of the subdirectories, in the order they were first added.
    u32 childDirCount;
    FileCacheFile* files; // NOTE: In the order given to fcacheAddDir.
    u32 fileCount;
} FileCacheListing;

FileCache fcacheCreate(uptr pageSize);
// Copies the files in. Returns 0, leaving the cache as it was, when a block can't be allocated or the path and one file
// don't fit in one block.
b32 fcacheAddDir(FileCache* cache, Str32 dirName, FileCacheFile* files, u32 fileCount);
b32 fcacheHasDir(FileCache* cache, Str32 dirName);
// Arrays on stack; strings point into the cache and stay valid until the next fcacheAddDir. Empty when the stack is full.
FileCacheListing fcacheListDir(FileCache* cache, MemoryStack* stack, Str32 dirName);
