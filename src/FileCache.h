#pragma once

// File cache: every directory listed so far, in RAM for the app's run, plus the open directory ready to draw.
//
// Cold: each directory's files packed into fixed-size blocks, a chain per directory, so a refresh frees exactly its
// own blocks for reuse. A hash trie (4 children a node, 2 hash bits a level) maps a directory's path to its chain: no
// resize, no limit. Directories are never removed.
// Hot: the open directory unpacked into a flat RcloneFile array, sorted. Names point into the cold blocks; paths are
// not kept (a file's path is the open path, "/", its name).

#include "Base.h"
#include "Memory.h"
#include "Rclone.h"

typedef struct FcBlock FcBlock;
typedef struct FcDir FcDir;

typedef struct FileCache
{
    MemoryStack dirs; // NOTE: Trie nodes and their paths, never freed.
    MemoryStack blocks;
    FcBlock* freeBlocks;
    FcDir* root;

    MemoryStack hot; // NOTE: The open path, then the open directory's files.
    MemoryStackMark hotFiles;
    Str32 openPath;
    b32 openCached; // NOTE: 0 until the open directory was listed once.
    RcloneFile* files;
    u32 fileCount;
    RcloneSort sort; // NOTE: The order of files, kept across fcOpen.
} FileCache;

// Reserves address space only. Returns 0 when the OS won't.
b32 fcCreate(FileCache* cache);
// Opens path: copies it, and fills files from the cache when it was listed before.
void fcOpen(FileCache* cache, Str32 path);
// Puts a listing of path in the cache, replacing the one there. Refreshes files when path is open.
void fcStore(FileCache* cache, Str32 path, const RcloneFile* files, u32 count);
// Sorts the open directory's files, and those opened later.
void fcSort(FileCache* cache, RcloneSort sort);
