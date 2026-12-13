#include "FileCache.h"
#include "Strings.h"

#include <string.h>

// NOTE: A block is this header, the directory name's characters, then the files: each a FileCacheFileEntry with its
// key's characters right after it. Each entry starts aligned for its fields.
struct FileCacheBlock
{
    FileCacheBlock* nextAnotherDirBlock; // NOTE: Set in a directory's first block only.
    FileCacheBlock* nextThisDirBlock; // NOTE: The same directory's next block.
    u32 dirNameLength; // NOTE: Characters.
    u32 fileCount;
    uptr nextEntryOffset; // NOTE: Where the next file entry goes, in bytes from the block start.
};

typedef struct FileCacheFileEntry
{
    uptr size;
    i64 modifiedTime;
    u32 keyLength; // NOTE: Characters.
} FileCacheFileEntry;

// NOTE: Where the first file entry starts: after the header and the directory name.
static uptr fcacheGetFirstEntryOffset(Str32 dirName)
{
    uptr size = sizeof(FileCacheBlock) + dirName.size * sizeof(u32);
    return AlignTo(size, FileCacheFileEntry);
}

// NOTE: Bytes from this file entry to the next.
static uptr fcacheGetFileEntrySize(Str32 key)
{
    uptr size = sizeof(FileCacheFileEntry) + key.size * sizeof(u32);
    return AlignTo(size, FileCacheFileEntry);
}

static Str32 fcacheGetBlockDirName(FileCacheBlock* block)
{
    Str32 dirName = {0};
    dirName.data = (u32*)(block + 1);
    dirName.size = block->dirNameLength;
    return dirName;
}

static FileCacheBlock* fcacheAllocDirBlock(FileCache* cache, Str32 dirName)
{
    FileCacheBlock* block = mmBlockAlloc(&cache->blockAllocator);
    if (!block)
    {
        return 0;
    }
    FileCacheBlock emptyBlock = {0};
    *block = emptyBlock;
    block->dirNameLength = (u32)dirName.size;
    if (dirName.size)
    {
        memcpy(block + 1, dirName.data, dirName.size * sizeof(u32));
    }
    block->nextEntryOffset = fcacheGetFirstEntryOffset(dirName);
    return block;
}

static void fcacheFreeDirBlocks(FileCache* cache, FileCacheBlock* dirFirstBlock)
{
    FileCacheBlock* block = dirFirstBlock;
    while (block)
    {
        FileCacheBlock* nextThisDirBlock = block->nextThisDirBlock;
        mmBlockFree(&cache->blockAllocator, block);
        block = nextThisDirBlock;
    }
}

// NOTE: childDirName is one level below parentDirName: "a/b" under "a", "a" under the root "".
static b32 fcacheIsChildDir(Str32 parentDirName, Str32 childDirName)
{
    uptr childNameStartIndex = 0;
    if (parentDirName.size)
    {
        b32 hasRoomForChildName = childDirName.size > parentDirName.size + 1;
        b32 startsWithParentDir = hasRoomForChildName && str32StartsWith(childDirName, parentDirName);
        b32 hasSeparatorAfterParentDir = startsWithParentDir && childDirName.data[parentDirName.size] == '/';
        if (!hasSeparatorAfterParentDir)
        {
            return 0;
        }
        childNameStartIndex = parentDirName.size + 1;
    }
    if (childDirName.size == childNameStartIndex)
    {
        return 0;
    }
    for (uptr i = childNameStartIndex; i < childDirName.size; i += 1)
    {
        if (childDirName.data[i] == '/')
        {
            return 0;
        }
    }
    return 1;
}

FileCache fcacheCreate(uptr pageSize)
{
    FileCache cache = {0};
    cache.blockAllocator = mmCreateBlockAllocator(pageSize);
    return cache;
}

b32 fcacheAddDir(FileCache* cache, Str32 dirName, FileCacheFile* files, u32 fileCount)
{
    uptr blockSize = cache->blockAllocator.blockSize;
    uptr firstEntryOffset = fcacheGetFirstEntryOffset(dirName);
    if (firstEntryOffset > blockSize)
    {
        return 0;
    }
    for (u32 i = 0; i < fileCount; i += 1)
    {
        if (fcacheGetFileEntrySize(files[i].key) > blockSize - firstEntryOffset)
        {
            return 0;
        }
    }

    // NOTE: The new chain is built in full before the oldFirstBlock one goes, so a failure leaves the cache as it was.
    FileCacheBlock* newFirstBlock = fcacheAllocDirBlock(cache, dirName);
    if (!newFirstBlock)
    {
        return 0;
    }
    FileCacheBlock* block = newFirstBlock;
    for (u32 i = 0; i < fileCount; i += 1)
    {
        FileCacheFile* file = &files[i];
        uptr fileEntrySize = fcacheGetFileEntrySize(file->key);
        if (block->nextEntryOffset + fileEntrySize > blockSize)
        {
            FileCacheBlock* newBlock = fcacheAllocDirBlock(cache, dirName);
            if (!newBlock)
            {
                fcacheFreeDirBlocks(cache, newFirstBlock);
                return 0;
            }
            block->nextThisDirBlock = newBlock;
            block = newBlock;
        }
        FileCacheFileEntry* fileEntry = (FileCacheFileEntry*)((u8*)block + block->nextEntryOffset);
        fileEntry->size = file->size;
        fileEntry->modifiedTime = file->modifiedTime;
        fileEntry->keyLength = (u32)file->key.size;
        if (file->key.size)
        {
            memcpy(fileEntry + 1, file->key.data, file->key.size * sizeof(u32));
        }
        block->nextEntryOffset += fileEntrySize;
        block->fileCount += 1;
    }

    // NOTE: dirFirstBlockLink ends on the pointer to the directory's old first block, or on the list's end. A replaced
    // directory keeps its place; a new one goes last.
    FileCacheBlock** dirFirstBlockLink = &cache->firstBlock;
    while (*dirFirstBlockLink && !str32Equals(fcacheGetBlockDirName(*dirFirstBlockLink), dirName))
    {
        dirFirstBlockLink = &(*dirFirstBlockLink)->nextAnotherDirBlock;
    }
    FileCacheBlock* oldFirstBlock = *dirFirstBlockLink;
    if (oldFirstBlock)
    {
        newFirstBlock->nextAnotherDirBlock = oldFirstBlock->nextAnotherDirBlock;
        fcacheFreeDirBlocks(cache, oldFirstBlock);
    }
    *dirFirstBlockLink = newFirstBlock;
    return 1;
}

b32 fcacheHasDir(FileCache* cache, Str32 dirName)
{
    for (FileCacheBlock* block = cache->firstBlock; block; block = block->nextAnotherDirBlock)
    {
        if (str32Equals(fcacheGetBlockDirName(block), dirName))
        {
            return 1;
        }
    }
    return 0;
}

FileCacheListing fcacheListDir(FileCache* cache, MemoryStack* stack, Str32 dirName)
{
    FileCacheListing listing = {0};
    FileCacheBlock* dirFirstBlock = 0;
    u32 childDirCount = 0;
    for (FileCacheBlock* block = cache->firstBlock; block; block = block->nextAnotherDirBlock)
    {
        Str32 childDirName = fcacheGetBlockDirName(block);
        if (fcacheIsChildDir(dirName, childDirName))
        {
            childDirCount += 1;
        }
        else if (str32Equals(childDirName, dirName))
        {
            dirFirstBlock = block;
        }
    }
    u32 fileCount = 0;
    for (FileCacheBlock* block = dirFirstBlock; block; block = block->nextThisDirBlock)
    {
        fileCount += block->fileCount;
    }

    MemoryStackMark stackMark = mmStackGetMark(stack);
    Str32* childDirNames = mmStackPushAligned(stack, childDirCount * sizeof(Str32), _Alignof(Str32));
    FileCacheFile* files = mmStackPushAligned(stack, fileCount * sizeof(FileCacheFile), _Alignof(FileCacheFile));
    // NOTE: A push of 0 bytes may return 0; only a failed real push means the stack is full.
    if ((childDirCount && !childDirNames) || (fileCount && !files))
    {
        mmStackRewind(stack, stackMark);
        return listing;
    }

    for (FileCacheBlock* block = cache->firstBlock; block; block = block->nextAnotherDirBlock)
    {
        Str32 childDirName = fcacheGetBlockDirName(block);
        if (fcacheIsChildDir(dirName, childDirName))
        {
            childDirNames[listing.childDirCount] = childDirName;
            listing.childDirCount += 1;
        }
    }
    for (FileCacheBlock* block = dirFirstBlock; block; block = block->nextThisDirBlock)
    {
        uptr fileEntryOffset = fcacheGetFirstEntryOffset(dirName);
        for (u32 i = 0; i < block->fileCount; i += 1)
        {
            FileCacheFileEntry* fileEntry = (FileCacheFileEntry*)((u8*)block + fileEntryOffset);
            FileCacheFile* file = &files[listing.fileCount];
            file->key.data = (u32*)(fileEntry + 1);
            file->key.size = fileEntry->keyLength;
            file->size = fileEntry->size;
            file->modifiedTime = fileEntry->modifiedTime;
            listing.fileCount += 1;
            fileEntryOffset += fcacheGetFileEntrySize(file->key);
        }
    }
    listing.childDirNames = childDirNames;
    listing.files = files;
    return listing;
}
