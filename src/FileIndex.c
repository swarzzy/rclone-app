#include "FileIndex.h"
#include "Strings.h"

#include <string.h>

// NOTE: A block is this header, the directory name's characters, then the files: each a FileIndexFileEntry with its
// key's characters right after it. Each entry starts aligned for its fields.
struct FileIndexBlock
{
    FileIndexBlock* nextAnotherDirBlock; // NOTE: Set in a directory's first block only.
    FileIndexBlock* nextThisDirBlock; // NOTE: The same directory's next block.
    u32 dirNameLength; // NOTE: Characters.
    u32 fileCount;
    uptr nextEntryOffset; // NOTE: Where the next file entry goes, in bytes from the block start.
};

typedef struct FileIndexFileEntry
{
    uptr size;
    i64 modifiedTime;
    u32 keyLength; // NOTE: Characters.
} FileIndexFileEntry;

// NOTE: Where the first file entry starts: after the header and the directory name.
static uptr fiGetFirstEntryOffset(Str32 dirName)
{
    uptr size = sizeof(FileIndexBlock) + dirName.size * sizeof(u32);
    return AlignTo(size, FileIndexFileEntry);
}

// NOTE: Bytes from this file entry to the next.
static uptr fiGetFileEntrySize(Str32 key)
{
    uptr size = sizeof(FileIndexFileEntry) + key.size * sizeof(u32);
    return AlignTo(size, FileIndexFileEntry);
}

static Str32 fiGetBlockDirName(FileIndexBlock* block)
{
    Str32 dirName = {0};
    dirName.data = (u32*)(block + 1);
    dirName.size = block->dirNameLength;
    return dirName;
}

static FileIndexBlock* fiAllocDirBlock(FileIndex* index, Str32 dirName)
{
    FileIndexBlock* block = mmBlockAlloc(&index->blockAllocator);
    if (!block)
    {
        return 0;
    }
    FileIndexBlock emptyBlock = {0};
    *block = emptyBlock;
    block->dirNameLength = (u32)dirName.size;
    if (dirName.size)
    {
        memcpy(block + 1, dirName.data, dirName.size * sizeof(u32));
    }
    block->nextEntryOffset = fiGetFirstEntryOffset(dirName);
    return block;
}

static void fiFreeDirBlocks(FileIndex* index, FileIndexBlock* dirFirstBlock)
{
    FileIndexBlock* block = dirFirstBlock;
    while (block)
    {
        FileIndexBlock* nextThisDirBlock = block->nextThisDirBlock;
        mmBlockFree(&index->blockAllocator, block);
        block = nextThisDirBlock;
    }
}

// NOTE: childDirName is one level below parentDirName: "a/b" under "a", "a" under the root "".
static b32 fiIsChildDir(Str32 parentDirName, Str32 childDirName)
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

FileIndex fiCreateIndex(uptr pageSize)
{
    FileIndex index = {0};
    index.blockAllocator = mmCreateBlockAllocator(pageSize);
    return index;
}

b32 fiAddDir(FileIndex* index, Str32 dirName, FileIndexFile* files, u32 fileCount)
{
    uptr blockSize = index->blockAllocator.blockSize;
    uptr firstEntryOffset = fiGetFirstEntryOffset(dirName);
    if (firstEntryOffset > blockSize)
    {
        return 0;
    }
    for (u32 i = 0; i < fileCount; i += 1)
    {
        if (fiGetFileEntrySize(files[i].key) > blockSize - firstEntryOffset)
        {
            return 0;
        }
    }

    // NOTE: The new chain is built in full before the oldFirstBlock one goes, so a failure leaves the index as it was.
    FileIndexBlock* newFirstBlock = fiAllocDirBlock(index, dirName);
    if (!newFirstBlock)
    {
        return 0;
    }
    FileIndexBlock* block = newFirstBlock;
    for (u32 i = 0; i < fileCount; i += 1)
    {
        FileIndexFile* file = &files[i];
        uptr fileEntrySize = fiGetFileEntrySize(file->key);
        if (block->nextEntryOffset + fileEntrySize > blockSize)
        {
            FileIndexBlock* newBlock = fiAllocDirBlock(index, dirName);
            if (!newBlock)
            {
                fiFreeDirBlocks(index, newFirstBlock);
                return 0;
            }
            block->nextThisDirBlock = newBlock;
            block = newBlock;
        }
        FileIndexFileEntry* fileEntry = (FileIndexFileEntry*)((u8*)block + block->nextEntryOffset);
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
    FileIndexBlock** dirFirstBlockLink = &index->firstBlock;
    while (*dirFirstBlockLink && !str32Equals(fiGetBlockDirName(*dirFirstBlockLink), dirName))
    {
        dirFirstBlockLink = &(*dirFirstBlockLink)->nextAnotherDirBlock;
    }
    FileIndexBlock* oldFirstBlock = *dirFirstBlockLink;
    if (oldFirstBlock)
    {
        newFirstBlock->nextAnotherDirBlock = oldFirstBlock->nextAnotherDirBlock;
        fiFreeDirBlocks(index, oldFirstBlock);
    }
    *dirFirstBlockLink = newFirstBlock;
    return 1;
}

FileIndexListing fiListDir(FileIndex* index, MemoryStack* stack, Str32 dirName)
{
    FileIndexListing listing = {0};
    FileIndexBlock* dirFirstBlock = 0;
    u32 childDirCount = 0;
    for (FileIndexBlock* block = index->firstBlock; block; block = block->nextAnotherDirBlock)
    {
        Str32 childDirName = fiGetBlockDirName(block);
        if (fiIsChildDir(dirName, childDirName))
        {
            childDirCount += 1;
        }
        else if (str32Equals(childDirName, dirName))
        {
            dirFirstBlock = block;
        }
    }
    u32 fileCount = 0;
    for (FileIndexBlock* block = dirFirstBlock; block; block = block->nextThisDirBlock)
    {
        fileCount += block->fileCount;
    }

    MemoryStackMark stackMark = mmStackGetMark(stack);
    Str32* childDirNames = mmStackPushAligned(stack, childDirCount * sizeof(Str32), _Alignof(Str32));
    FileIndexFile* files = mmStackPushAligned(stack, fileCount * sizeof(FileIndexFile), _Alignof(FileIndexFile));
    // NOTE: A push of 0 bytes may return 0; only a failed real push means the stack is full.
    if ((childDirCount && !childDirNames) || (fileCount && !files))
    {
        mmStackRewind(stack, stackMark);
        return listing;
    }

    for (FileIndexBlock* block = index->firstBlock; block; block = block->nextAnotherDirBlock)
    {
        Str32 childDirName = fiGetBlockDirName(block);
        if (fiIsChildDir(dirName, childDirName))
        {
            childDirNames[listing.childDirCount] = childDirName;
            listing.childDirCount += 1;
        }
    }
    for (FileIndexBlock* block = dirFirstBlock; block; block = block->nextThisDirBlock)
    {
        uptr fileEntryOffset = fiGetFirstEntryOffset(dirName);
        for (u32 i = 0; i < block->fileCount; i += 1)
        {
            FileIndexFileEntry* fileEntry = (FileIndexFileEntry*)((u8*)block + fileEntryOffset);
            FileIndexFile* file = &files[listing.fileCount];
            file->key.data = (u32*)(fileEntry + 1);
            file->key.size = fileEntry->keyLength;
            file->size = fileEntry->size;
            file->modifiedTime = fileEntry->modifiedTime;
            listing.fileCount += 1;
            fileEntryOffset += fiGetFileEntrySize(file->key);
        }
    }
    listing.childDirNames = childDirNames;
    listing.files = files;
    return listing;
}
