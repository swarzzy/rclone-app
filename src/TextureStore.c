#include "TextureStore.h"

#include <string.h>

TextureStore g_RenderTextures;

u8* texGetBlockRows(TextureBlock* block)
{
    return (u8*)(block + 1);
}

u32 texGetBlockRowCount(const TextureSlot* slot, u32 firstRow)
{
    u32 rowsLeft = slot->info.height - firstRow;
    if (rowsLeft < slot->rowsPerBlock)
    {
        return rowsLeft;
    }
    return slot->rowsPerBlock;
}

static void texFreeBlocks(TextureStore* store, TextureBlock* firstBlock)
{
    TextureBlock* block = firstBlock;
    while (block)
    {
        TextureBlock* nextBlock = block->nextBlock;
        mmBlockFree(store->blocks, block);
        block = nextBlock;
    }
}

static b32 texFillSlot(TextureStore* store, u32 texture, const char* name, const void* pixels, u32 width, u32 height, RenderFormat format)
{
    Assert(width > 0 && height > 0 && format < RenderFormat_Count);
    // NOTE: A zeroed allocator has no blocks.
    if (store->blocks->blockSize <= sizeof(TextureBlock))
    {
        return 0;
    }
    uptr rowSize = (uptr)width * rGetFormatPixelSize(format);
    uptr blockRowsSize = store->blocks->blockSize - sizeof(TextureBlock);
    if (rowSize > blockRowsSize)
    {
        return 0;
    }
    uptr rowsPerBlock = blockRowsSize / rowSize;
    if (rowsPerBlock > height)
    {
        rowsPerBlock = height;
    }

    TextureSlot slot =
    {
        .info =
        {
            .name = name,
            .width = width,
            .height = height,
            .format = format,
        },
        .isLive = 1,
        .rowSize = rowSize,
        .rowsPerBlock = (u32)rowsPerBlock,
    };
    TextureBlock** link = &slot.firstBlock;
    const u8* source = pixels;
    u32 firstRow = 0;
    while (firstRow < height)
    {
        TextureBlock* block = mmBlockAlloc(store->blocks);
        if (!block)
        {
            texFreeBlocks(store, slot.firstBlock);
            return 0;
        }
        block->nextBlock = 0;
        *link = block;
        link = &block->nextBlock;
        slot.info.blockCount += 1;

        u32 rowCount = texGetBlockRowCount(&slot, firstRow);
        uptr blockPixelsSize = rowCount * rowSize;
        if (source)
        {
            memcpy(texGetBlockRows(block), source + firstRow * rowSize, blockPixelsSize);
        }
        else
        {
            memset(texGetBlockRows(block), 0, blockPixelsSize);
        }
        firstRow += rowCount;
    }
    store->slots[texture] = slot;
    return 1;
}

b32 texInit(TextureStore* store, BlockAllocator* blocks)
{
    static const u32 white = 0xFFFFFFFF;
    store->blocks = blocks;
    store->slotCount = 1;
    return texFillSlot(store, RENDER_WHITE_TEXTURE, "white", &white, 1, 1, RenderFormat_Rgba8);
}

u32 texCreate(TextureStore* store, const char* name, const void* pixels, u32 width, u32 height, RenderFormat format)
{
    u32 texture = RENDER_WHITE_TEXTURE + 1;
    while (texture < store->slotCount && store->slots[texture].isLive)
    {
        texture += 1;
    }
    if (texture == RENDER_MAX_TEXTURES || !texFillSlot(store, texture, name, pixels, width, height, format))
    {
        return RENDER_WHITE_TEXTURE;
    }
    if (texture == store->slotCount)
    {
        store->slotCount += 1;
    }
    return texture;
}

void texDestroy(TextureStore* store, u32 texture)
{
    Assert(texture != RENDER_WHITE_TEXTURE && texture < store->slotCount && store->slots[texture].isLive);
    // NOTE: Release ignores the white texture and a texture already destroyed.
    if (texture == RENDER_WHITE_TEXTURE || texture >= store->slotCount || !store->slots[texture].isLive)
    {
        return;
    }
    texFreeBlocks(store, store->slots[texture].firstBlock);
    TextureSlot empty = {0};
    store->slots[texture] = empty;
}

u8* texGetRow(TextureStore* store, u32 texture, u32 y)
{
    Assert(texture < store->slotCount && store->slots[texture].isLive && y < store->slots[texture].info.height);
    TextureSlot* slot = &store->slots[texture];
    TextureBlock* block = slot->firstBlock;
    for (u32 blockIndex = y / slot->rowsPerBlock; blockIndex > 0; blockIndex -= 1)
    {
        block = block->nextBlock;
    }
    return texGetBlockRows(block) + (uptr)(y % slot->rowsPerBlock) * slot->rowSize;
}

u8* rGetTextureRow(u32 texture, u32 y)
{
    return texGetRow(&g_RenderTextures, texture, y);
}

u32 rGetTextureCount(void)
{
    return g_RenderTextures.slotCount;
}

const RenderTextureInfo* rGetTexture(u32 texture)
{
    if (texture >= g_RenderTextures.slotCount || !g_RenderTextures.slots[texture].isLive)
    {
        return 0;
    }
    return &g_RenderTextures.slots[texture].info;
}
