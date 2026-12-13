#include "FileIndex.h"
#include "Strings.h"

#include <string.h>

// NOTE: A block is this header, the directory path's characters, then the files: each an entry, its key's characters
// right after it. Each entry starts aligned for its fields.
struct FileIndexBlock
{
    FileIndexBlock* nextDir; // NOTE: Set in a directory's first block only.
    FileIndexBlock* next; // NOTE: The same directory's next block.
    u32 dirSize; // NOTE: Characters.
    u32 fileCount;
    uptr used; // NOTE: Bytes from the block start, header included.
};

typedef struct FileIndexEntry
{
    uptr size;
    i64 modified;
    u32 keySize; // NOTE: Characters.
} FileIndexEntry;

static uptr fiAlignToEntry(uptr size)
{
    uptr alignment = _Alignof(FileIndexEntry);
    return (size + alignment - 1) / alignment * alignment;
}

// NOTE: Where the first entry starts: after the header and the directory path.
static uptr fiBlockStart(Str32 dir)
{
    uptr size = sizeof(FileIndexBlock) + dir.size * sizeof(u32);
    return fiAlignToEntry(size);
}

// NOTE: From this entry to the next.
static uptr fiEntrySize(Str32 key)
{
    uptr size = sizeof(FileIndexEntry) + key.size * sizeof(u32);
    return fiAlignToEntry(size);
}

static Str32 fiBlockDir(FileIndexBlock* block)
{
    Str32 dir = {0};
    dir.data = (u32*)(block + 1);
    dir.size = block->dirSize;
    return dir;
}

static FileIndexBlock* fiNewBlock(FileIndex* index, Str32 dir)
{
    FileIndexBlock* block = mmBlockAlloc(&index->blocks);
    if (!block)
    {
        return 0;
    }
    FileIndexBlock empty = {0};
    *block = empty;
    block->dirSize = (u32)dir.size;
    if (dir.size)
    {
        memcpy(block + 1, dir.data, dir.size * sizeof(u32));
    }
    block->used = fiBlockStart(dir);
    return block;
}

static void fiFreeChain(FileIndex* index, FileIndexBlock* block)
{
    while (block)
    {
        FileIndexBlock* next = block->next;
        mmBlockFree(&index->blocks, block);
        block = next;
    }
}

// NOTE: path is one level below parent: "a/b" under "a", "a" under the root "".
static b32 fiIsChild(Str32 parent, Str32 path)
{
    uptr start = 0;
    if (parent.size)
    {
        if (path.size <= parent.size + 1 || !str32StartsWith(path, parent) || path.data[parent.size] != '/')
        {
            return 0;
        }
        start = parent.size + 1;
    }
    if (path.size == start)
    {
        return 0;
    }
    for (uptr i = start; i < path.size; i += 1)
    {
        if (path.data[i] == '/')
        {
            return 0;
        }
    }
    return 1;
}

FileIndex fiCreate(uptr pageSize)
{
    FileIndex index = {0};
    index.blocks = mmCreateBlockAllocator(pageSize);
    return index;
}

b32 fiAddDir(FileIndex* index, Str32 dir, FileIndexFile* files, u32 fileCount)
{
    uptr blockSize = index->blocks.blockSize;
    uptr start = fiBlockStart(dir);
    if (start > blockSize)
    {
        return 0;
    }
    for (u32 i = 0; i < fileCount; i += 1)
    {
        if (fiEntrySize(files[i].key) > blockSize - start)
        {
            return 0;
        }
    }

    // NOTE: The new chain is built in full before the old one goes, so a failure leaves the index as it was.
    FileIndexBlock* first = fiNewBlock(index, dir);
    if (!first)
    {
        return 0;
    }
    FileIndexBlock* block = first;
    for (u32 i = 0; i < fileCount; i += 1)
    {
        FileIndexFile* file = &files[i];
        uptr entrySize = fiEntrySize(file->key);
        if (block->used + entrySize > blockSize)
        {
            FileIndexBlock* next = fiNewBlock(index, dir);
            if (!next)
            {
                fiFreeChain(index, first);
                return 0;
            }
            block->next = next;
            block = next;
        }
        FileIndexEntry* entry = (FileIndexEntry*)((u8*)block + block->used);
        entry->size = file->size;
        entry->modified = file->modified;
        entry->keySize = (u32)file->key.size;
        if (file->key.size)
        {
            memcpy(entry + 1, file->key.data, file->key.size * sizeof(u32));
        }
        block->used += entrySize;
        block->fileCount += 1;
    }

    // NOTE: A replaced directory keeps its place in the list; a new one goes last.
    FileIndexBlock** link = &index->firstDir;
    while (*link && !str32Equals(fiBlockDir(*link), dir))
    {
        link = &(*link)->nextDir;
    }
    FileIndexBlock* old = *link;
    if (old)
    {
        first->nextDir = old->nextDir;
        fiFreeChain(index, old);
    }
    *link = first;
    return 1;
}

FileIndexListing fiListDir(FileIndex* index, MemoryStack* stack, Str32 dir)
{
    FileIndexListing listing = {0};
    FileIndexBlock* found = 0;
    u32 dirCount = 0;
    for (FileIndexBlock* block = index->firstDir; block; block = block->nextDir)
    {
        Str32 path = fiBlockDir(block);
        if (fiIsChild(dir, path))
        {
            dirCount += 1;
        }
        else if (str32Equals(path, dir))
        {
            found = block;
        }
    }
    u32 fileCount = 0;
    for (FileIndexBlock* block = found; block; block = block->next)
    {
        fileCount += block->fileCount;
    }

    MemoryStackMark mark = mmStackGetMark(stack);
    Str32* dirs = mmStackPushAligned(stack, dirCount * sizeof(Str32), _Alignof(Str32));
    FileIndexFile* files = mmStackPushAligned(stack, fileCount * sizeof(FileIndexFile), _Alignof(FileIndexFile));
    // NOTE: A push of 0 bytes may return 0; only a failed real push means the stack is full.
    if ((dirCount && !dirs) || (fileCount && !files))
    {
        mmStackRewind(stack, mark);
        return listing;
    }

    for (FileIndexBlock* block = index->firstDir; block; block = block->nextDir)
    {
        Str32 path = fiBlockDir(block);
        if (fiIsChild(dir, path))
        {
            dirs[listing.dirCount] = path;
            listing.dirCount += 1;
        }
    }
    for (FileIndexBlock* block = found; block; block = block->next)
    {
        uptr offset = fiBlockStart(dir);
        for (u32 i = 0; i < block->fileCount; i += 1)
        {
            FileIndexEntry* entry = (FileIndexEntry*)((u8*)block + offset);
            FileIndexFile* file = &files[listing.fileCount];
            file->key.data = (u32*)(entry + 1);
            file->key.size = entry->keySize;
            file->size = entry->size;
            file->modified = entry->modified;
            listing.fileCount += 1;
            offset += fiEntrySize(file->key);
        }
    }
    listing.dirs = dirs;
    listing.files = files;
    return listing;
}
