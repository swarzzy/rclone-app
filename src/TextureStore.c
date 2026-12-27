#include "TextureStore.h"
#include "Platform.h"

#include <string.h>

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
        slot.info.allocatedSize += store->blocks->blockSize;

        u32 rowCount = texGetBlockRowCount(&slot, firstRow);

        uptr blockPixelsSize = rowCount * rowSize;
        u8* blockRows = texGetBlockRows(block);
        if (source)
        {
            memcpy(blockRows, source + firstRow * rowSize, blockPixelsSize);
        }
        else
        {
            memset(blockRows, 0, blockPixelsSize);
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

// NOTE: The lowest free slot above the white texture, RENDER_MAX_TEXTURES when none is free.
static u32 texFindFreeSlot(TextureStore* store)
{
    u32 texture = RENDER_WHITE_TEXTURE + 1;
    while (texture < store->slotCount && store->slots[texture].isLive)
    {
        texture += 1;
    }
    return texture;
}

u32 texCreate(TextureStore* store, const char* name, const void* pixels, u32 width, u32 height, RenderFormat format)
{
    u32 texture = texFindFreeSlot(store);
    b32 isFilled = texture < RENDER_MAX_TEXTURES && texFillSlot(store, texture, name, pixels, width, height, format);
    if (!isFilled)
    {
        return RENDER_WHITE_TEXTURE;
    }

    if (texture == store->slotCount)
    {
        store->slotCount += 1;
    }
    return texture;
}

u32 texCreateAtlas(TextureStore* store, const char* name, u32 width, u32 height, u32 maxHeight)
{
    Assert(width > 0 && height > 0 && height <= maxHeight);
    u32 texture = texFindFreeSlot(store);
    if (texture == RENDER_MAX_TEXTURES)
    {
        return RENDER_WHITE_TEXTURE;
    }

    u8* pixels = sysReservePages((uptr)width * maxHeight);
    if (!pixels)
    {
        return RENDER_WHITE_TEXTURE;
    }

    uptr pixelsSize = (uptr)width * height;
    b32 isCommitted = sysCommitPages(pixels, pixelsSize);
    if (!isCommitted)
    {
        sysFreePages(pixels);
        return RENDER_WHITE_TEXTURE;
    }

    TextureSlot slot =
    {
        .info =
        {
            .name = name,
            .width = width,
            .height = height,
            .format = RenderFormat_R8,
            .allocatedSize = pixelsSize,
        },
        .isLive = 1,
        .rowSize = width,
        .atlasPixels = pixels,
        .atlasMaxHeight = maxHeight,
    };
    store->slots[texture] = slot;

    if (texture == store->slotCount)
    {
        store->slotCount += 1;
    }
    return texture;
}

b32 texGrowAtlas(TextureStore* store, u32 texture, u32 height)
{
    Assert(texture < store->slotCount && store->slots[texture].atlasPixels);
    TextureSlot* slot = &store->slots[texture];
    Assert(height > slot->info.height);
    if (height > slot->atlasMaxHeight)
    {
        return 0;
    }

    // NOTE: Committing the old rows again keeps their pixels.
    uptr pixelsSize = slot->rowSize * height;
    b32 isCommitted = sysCommitPages(slot->atlasPixels, pixelsSize);
    if (!isCommitted)
    {
        return 0;
    }

    slot->info.height = height;
    slot->info.allocatedSize = pixelsSize;
    return 1;
}

void texWriteAtlas(TextureStore* store, u32 texture, DrawRect rect, const u8* pixels)
{
    Assert(texture < store->slotCount && store->slots[texture].atlasPixels);
    TextureSlot* slot = &store->slots[texture];
    Assert(rect.x0 >= 0 && rect.x0 < rect.x1 && rect.x1 <= (i32)slot->info.width);
    Assert(rect.y0 >= 0 && rect.y0 < rect.y1 && rect.y1 <= (i32)slot->info.height);

    uptr rectRowSize = (uptr)(rect.x1 - rect.x0);
    const u8* source = pixels;
    for (i32 y = rect.y0; y < rect.y1; y += 1)
    {
        u8* row = slot->atlasPixels + (uptr)y * slot->rowSize;
        memcpy(row + rect.x0, source, rectRowSize);
        source += rectRowSize;
    }
}

void texDestroy(TextureStore* store, u32 texture)
{
    Assert(texture != RENDER_WHITE_TEXTURE && texture < store->slotCount && store->slots[texture].isLive);
    // NOTE: Release ignores the white texture and a texture already destroyed.
    if (texture == RENDER_WHITE_TEXTURE || texture >= store->slotCount || !store->slots[texture].isLive)
    {
        return;
    }

    if (store->slots[texture].atlasPixels)
    {
        sysFreePages(store->slots[texture].atlasPixels);
    }
    texFreeBlocks(store, store->slots[texture].firstBlock);

    TextureSlot empty = {0};
    store->slots[texture] = empty;
}

const RenderTextureInfo* texGetInfo(TextureStore* store, u32 texture)
{
    if (texture >= store->slotCount || !store->slots[texture].isLive)
    {
        return 0;
    }
    return &store->slots[texture].info;
}
