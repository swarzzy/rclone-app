#pragma once

// Texture store: the renderer's CPU copy of every texture, the part of the renderer that doesn't depend on the
// backend. Private to the backends (D3D11Renderer.c) and the tests.
//
// A texture is a chain of blocks from one BlockAllocator. A block starts with the link to the next block, then holds
// rowsPerBlock whole rows: a row never crosses blocks, so every row is one contiguous run and a backend uploads each
// block's rows with one copy. A small texture leaves its one block partly empty.

#include "Base.h"
#include "Memory.h"
#include "Renderer.h"

typedef struct TextureBlock TextureBlock;
struct TextureBlock
{
    TextureBlock* nextBlock;
    // NOTE: The rows follow, from texGetBlockRows.
};

typedef struct TextureSlot
{
    RenderTextureInfo info;
    b32 isLive;
    uptr rowSize; // NOTE: width times the format's pixel size.
    u32 rowsPerBlock;
    TextureBlock* firstBlock;
} TextureSlot;

typedef struct TextureStore
{
    BlockAllocator* blocks;
    u32 slotCount; // NOTE: Slots used so far, live or destroyed.
    TextureSlot slots[RENDER_MAX_TEXTURES];
} TextureStore;

// NOTE: The renderer's store, behind rGetTextureCount, rGetTexture and rGetTextureRow.
extern TextureStore g_RenderTextures;

// NOTE: Takes the blocks and creates the white texture in slot 0. Returns 0 when its block can't be allocated.
b32 texInit(TextureStore* store, BlockAllocator* blocks);
// NOTE: Takes the lowest free slot above the white texture. Returns 0 (the white texture) when no slot is free, a row is
// wider than a block holds, or the blocks run out.
u32 texCreate(TextureStore* store, const char* name, const void* pixels, u32 width, u32 height, RenderFormat format);
void texDestroy(TextureStore* store, u32 texture);
u8* texGetRow(TextureStore* store, u32 texture, u32 y);
u8* texGetBlockRows(TextureBlock* block);
// NOTE: Rows in the block that starts at row firstRow: rowsPerBlock, or fewer in the last block.
u32 texGetBlockRowCount(const TextureSlot* slot, u32 firstRow);
