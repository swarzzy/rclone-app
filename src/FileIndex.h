#pragma once

// File index: the app's cache of remote listings. One directory is a chain of blocks from a BlockAllocator, never
// sharing a block with another directory. Every block holds its directory's full path, then its files: key (full path),
// size, modified time. Directories are not entries; a directory exists when it was added, and its subdirectories are
// the added directories one level below it.
//
//     FileIndex index = fiCreate(input->pageSize);
//     fiAddDir(&index, Str32Lit("bucket/sub"), files, fileCount);   // replaces bucket/sub if it was added before
//     FileIndexListing listing = fiListDir(&index, &frameStack, Str32Lit("bucket"));
//
// Paths have no leading or trailing '/'; the root is "". Lookups walk every directory (stage 1: no hash yet).

#include "Base.h"
#include "Memory.h"

typedef struct FileIndexFile
{
    Str32 key; // NOTE: Full path, starting with the directory's path.
    uptr size; // NOTE: Bytes.
    i64 modified; // NOTE: Unix time, seconds.
} FileIndexFile;

typedef struct FileIndexBlock FileIndexBlock;

typedef struct FileIndex
{
    BlockAllocator blocks;
    FileIndexBlock* firstDir;
} FileIndex;

typedef struct FileIndexListing
{
    Str32* dirs; // NOTE: Full paths of the subdirectories, in the order they were first added.
    u32 dirCount;
    FileIndexFile* files; // NOTE: In the order given to fiAddDir.
    u32 fileCount;
} FileIndexListing;

FileIndex fiCreate(uptr pageSize);
// Copies the files in. Returns 0, leaving the index as it was, when a block can't be allocated or the path and one file
// don't fit in one block.
b32 fiAddDir(FileIndex* index, Str32 dir, FileIndexFile* files, u32 fileCount);
// Arrays on stack; strings point into the index and stay valid until the next fiAddDir. Empty when the stack is full.
FileIndexListing fiListDir(FileIndex* index, MemoryStack* stack, Str32 dir);
