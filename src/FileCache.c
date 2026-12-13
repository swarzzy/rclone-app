#include "FileCache.h"
#include "Strings.h"

#include <string.h>

// NOTE: An S3 name (one path segment) is at most 1024 bytes, so at most 1024 code points: one record always fits.
#define FC_BLOCK_SIZE Kilobytes(8)
#define FC_BLOCK_DATA (FC_BLOCK_SIZE - 16)

// NOTE: One file in a block, its name's code points right after it, the next record 8-byte aligned.
typedef struct FcRecord
{
    i64 size;
    u32 isDir;
    u32 nameSize;
} FcRecord;

struct FcBlock
{
    FcBlock* next;
    u64 used;
    u8 data[FC_BLOCK_DATA];
};

struct FcDir
{
    FcDir* children[4];
    Str32 path;
    FcBlock* first;
    u32 fileCount;
};

b32 fcCreate(FileCache* cache)
{
    FileCache none = {0};
    *cache = none;
    // NOTE: Address space only; pages are committed as the cache grows.
    cache->dirs = mmStackReserve(Gigabytes(4));
    cache->blocks = mmStackReserve(Gigabytes(64));
    cache->hot = mmStackReserve(Gigabytes(4));
    return cache->dirs.memory && cache->blocks.memory && cache->hot.memory;
}

// NOTE: 64-bit FNV-1a over the code points.
static u64 fcHashPath(Str32 path)
{
    u64 hash = 14695981039346656037ull;
    for (uptr i = 0; i < path.size; i += 1)
    {
        hash ^= path.data[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

// NOTE: The trie slot that holds path's directory, or the empty slot where it goes.
static FcDir** fcFindSlot(FileCache* cache, Str32 path)
{
    FcDir** slot = &cache->root;
    for (u64 hash = fcHashPath(path); *slot; hash <<= 2)
    {
        if (str32Equals((*slot)->path, path))
        {
            break;
        }
        slot = &(*slot)->children[hash >> 62];
    }
    return slot;
}

static uptr fcGetRecordSize(u32 nameSize)
{
    uptr size = sizeof(FcRecord) + nameSize * sizeof(u32);
    return (size + 7) & ~(uptr)7;
}

// NOTE: Unpacks the open directory into files, then sorts them. Leaves files empty when it isn't cached.
static void fcLoadOpen(FileCache* cache)
{
    mmStackRewind(&cache->hot, cache->hotFiles);
    cache->files = 0;
    cache->fileCount = 0;
    FcDir* dir = *fcFindSlot(cache, cache->openPath);
    cache->openCached = dir != 0;
    if (!dir)
    {
        return;
    }
    cache->files = mmStackPushAligned(&cache->hot, dir->fileCount * sizeof(RcloneFile), _Alignof(RcloneFile));
    if (!cache->files)
    {
        return;
    }
    u32 count = 0;
    for (FcBlock* block = dir->first; block; block = block->next)
    {
        for (u64 at = 0; at < block->used;)
        {
            FcRecord* record = (FcRecord*)(block->data + at);
            RcloneFile file =
            {
                .name =
                {
                    .data = (u32*)(record + 1),
                    .size = record->nameSize,
                },
                .isDir = record->isDir,
                .size = record->size,
            };
            cache->files[count] = file;
            count += 1;
            at += fcGetRecordSize(record->nameSize);
        }
    }
    cache->fileCount = count;
    rcSortFiles(cache->files, count, cache->sort);
}

void fcOpen(FileCache* cache, Str32 path)
{
    MemoryStackMark start = {0};
    mmStackRewind(&cache->hot, start);
    Str32 none = {0};
    cache->openPath = none;
    if (path.size)
    {
        cache->openPath.data = mmStackPushAligned(&cache->hot, path.size * sizeof(u32), _Alignof(u32));
        if (cache->openPath.data)
        {
            memcpy(cache->openPath.data, path.data, path.size * sizeof(u32));
            cache->openPath.size = path.size;
        }
    }
    cache->hotFiles = mmStackGetMark(&cache->hot);
    fcLoadOpen(cache);
}

static FcBlock* fcAllocateBlock(FileCache* cache)
{
    FcBlock* block = cache->freeBlocks;
    if (block)
    {
        cache->freeBlocks = block->next;
    }
    else
    {
        block = mmStackPushAligned(&cache->blocks, sizeof(FcBlock), _Alignof(FcBlock));
    }
    if (block)
    {
        block->next = 0;
        block->used = 0;
    }
    return block;
}

void fcStore(FileCache* cache, Str32 path, const RcloneFile* files, u32 count)
{
    FcDir** slot = fcFindSlot(cache, path);
    FcDir* dir = *slot;
    if (!dir)
    {
        dir = mmStackPushAligned(&cache->dirs, sizeof(FcDir), _Alignof(FcDir));
        u32* pathData = mmStackPushAligned(&cache->dirs, path.size * sizeof(u32), _Alignof(u32));
        if (!dir || (path.size && !pathData))
        {
            return;
        }
        FcDir empty = {0};
        *dir = empty;
        if (path.size)
        {
            memcpy(pathData, path.data, path.size * sizeof(u32));
            dir->path.data = pathData;
            dir->path.size = path.size;
        }
        *slot = dir;
    }

    // NOTE: The old listing's blocks go back to the free list: a refresh replaces, never appends.
    FcBlock* last = dir->first;
    while (last && last->next)
    {
        last = last->next;
    }
    if (last)
    {
        last->next = cache->freeBlocks;
        cache->freeBlocks = dir->first;
    }
    dir->first = 0;
    dir->fileCount = 0;

    uptr maxNameSize = (FC_BLOCK_DATA - sizeof(FcRecord)) / sizeof(u32);
    FcBlock* block = 0;
    for (u32 i = 0; i < count; i += 1)
    {
        Str32 name = files[i].name;
        if (name.size > maxNameSize)
        {
            // NOTE: Not an S3 name: cut so it fits a block.
            name.size = maxNameSize;
        }
        uptr size = fcGetRecordSize((u32)name.size);
        if (!block || block->used + size > FC_BLOCK_DATA)
        {
            FcBlock* next = fcAllocateBlock(cache);
            if (!next)
            {
                break;
            }
            if (block)
            {
                block->next = next;
            }
            else
            {
                dir->first = next;
            }
            block = next;
        }
        FcRecord* record = (FcRecord*)(block->data + block->used);
        record->size = files[i].size;
        record->isDir = files[i].isDir != 0;
        record->nameSize = (u32)name.size;
        if (name.size)
        {
            memcpy(record + 1, name.data, name.size * sizeof(u32));
        }
        block->used += size;
        dir->fileCount += 1;
    }

    if (str32Equals(path, cache->openPath))
    {
        fcLoadOpen(cache);
    }
}

void fcSort(FileCache* cache, RcloneSort sort)
{
    if (sort != cache->sort)
    {
        cache->sort = sort;
        rcSortFiles(cache->files, cache->fileCount, sort);
    }
}
