// Texture store (TextureStore.c): the renderer's CPU copy of textures, in chains of blocks.

static TextureStore g_TestStore;

static BlockAllocator testInitTextureStore(void)
{
    BlockAllocator blocks = mmCreateBlockAllocator(RENDER_TEXTURE_BLOCK_ALLOCATION_SIZE, Megabytes(128), testPageSize());
    TextureStore empty = {0};
    g_TestStore = empty;
    return blocks;
}

// NOTE: Frees every texture, the white one too, then the allocator's pages.
static void testFreeTextureStore(BlockAllocator* blocks)
{
    for (u32 texture = 0; texture < g_TestStore.slotCount; texture += 1)
    {
        texFreeBlocks(&g_TestStore, g_TestStore.slots[texture].firstBlock);
    }
    mmBlocksPurge(blocks);
    ExpectEq(blocks->blockCount, 0);
    mmReleaseBlockAllocator(blocks);
}

static u8 testGetTexturePixel(u32 x, u32 y)
{
    return (u8)(x * 7 + y * 13);
}

// NOTE: Every row lies inside one block's rows and reads back what was created.
static void testExpectTextureRowsInBlocks(u32 texture)
{
    TextureSlot* slot = &g_TestStore.slots[texture];
    uptr blockRowsSize = g_TestStore.blocks->blockSize - sizeof(TextureBlock);
    TextureBlock* block = slot->firstBlock;
    u32 rowInBlock = 0;
    for (u32 y = 0; y < slot->info.height; y += 1)
    {
        if (rowInBlock == slot->rowsPerBlock)
        {
            block = block->nextBlock;
            rowInBlock = 0;
        }
        Require(block);
        u8* row = texGetRow(&g_TestStore, texture, y);
        uptr rowOffset = (uptr)(row - texGetBlockRows(block));
        Require(rowOffset + slot->rowSize <= blockRowsSize);
        ExpectEq(rowOffset, (uptr)rowInBlock * slot->rowSize);
        for (u32 x = 0; x < slot->info.width; x += 1)
        {
            Require(row[x] == testGetTexturePixel(x, y));
        }
        rowInBlock += 1;
    }
    Expect(!block->nextBlock);
}

Test(TextureStoreWhite)
{
    BlockAllocator blocks = testInitTextureStore();
    Require(texInit(&g_TestStore, &blocks));
    ExpectEq(g_TestStore.slotCount, 1);
    TextureSlot* white = &g_TestStore.slots[RENDER_WHITE_TEXTURE];
    Expect(white->isLive && strcmp(white->info.name, "white") == 0);
    ExpectEq(white->info.blockCount, 1);
    ExpectEq(*(u32*)texGetRow(&g_TestStore, RENDER_WHITE_TEXTURE, 0), 0xFFFFFFFF);
    testFreeTextureStore(&blocks);
}

Test(TextureStoreCopiesPixels)
{
    BlockAllocator blocks = testInitTextureStore();
    Require(texInit(&g_TestStore, &blocks));
    u32 pixels[16 * 16] = {0};
    for (u32 i = 0; i < ArrayCount(pixels); i += 1)
    {
        pixels[i] = i;
    }
    u32 texture = texCreate(&g_TestStore, "icon", pixels, 16, 16, RenderFormat_Rgba8);
    Require(texture != RENDER_WHITE_TEXTURE);
    memset(pixels, 0, sizeof(pixels));
    const u32* row = (const u32*)texGetRow(&g_TestStore, texture, 5);
    ExpectEq(row[3], 5 * 16 + 3);

    // NOTE: No pixels gives zeros, also in a reused block that held pixels.
    texDestroy(&g_TestStore, texture);
    texture = texCreate(&g_TestStore, "zeros", 0, 16, 16, RenderFormat_Rgba8);
    Require(texture != RENDER_WHITE_TEXTURE);
    row = (const u32*)texGetRow(&g_TestStore, texture, 5);
    ExpectEq(row[3], 0);
    testFreeTextureStore(&blocks);
}

Test(TextureStoreRowsStayInBlocks)
{
    BlockAllocator blocks = testInitTextureStore();
    Require(texInit(&g_TestStore, &blocks));
    static u8 pixels[2048 * 2048];
    u32 sizes[] = {1, 16, 2048};
    u32 expectedBlockCounts[] = {1, 1, 67};
    for (u32 i = 0; i < ArrayCount(sizes); i += 1)
    {
        u32 size = sizes[i];
        for (u32 y = 0; y < size; y += 1)
        {
            for (u32 x = 0; x < size; x += 1)
            {
                pixels[y * size + x] = testGetTexturePixel(x, y);
            }
        }
        u32 texture = texCreate(&g_TestStore, "r8", pixels, size, size, RenderFormat_R8);
        Require(texture != RENDER_WHITE_TEXTURE);
        ExpectEq(g_TestStore.slots[texture].info.blockCount, expectedBlockCounts[i]);
        ExpectEq(g_TestStore.slots[texture].info.allocatedSize, expectedBlockCounts[i] * RENDER_TEXTURE_BLOCK_ALLOCATION_SIZE);
        testExpectTextureRowsInBlocks(texture);
    }
    testFreeTextureStore(&blocks);
}

Test(TextureStoreDestroyFreesBlocks)
{
    BlockAllocator blocks = testInitTextureStore();
    Require(texInit(&g_TestStore, &blocks));
    u32 first = texCreate(&g_TestStore, "first", 0, 1024, 100, RenderFormat_Rgba8);
    u32 second = texCreate(&g_TestStore, "second", 0, 16, 16, RenderFormat_Rgba8);
    Require(first == 1 && second == 2);
    uptr blockCount = blocks.blockCount;
    ExpectEq(blockCount, 1 + g_TestStore.slots[first].info.blockCount + 1);

    texDestroy(&g_TestStore, first);
    Expect(!g_TestStore.slots[first].isLive);
    ExpectEq(g_TestStore.slotCount, 3);
    u32 freeCount = 0;
    for (BlockHeader* header = blocks.freeList; header; header = header->nextFreeBlock)
    {
        freeCount += 1;
    }
    ExpectEq(freeCount, blockCount - 2);

    // NOTE: The next texture takes the freed slot and its blocks, no new ones.
    u32 reused = texCreate(&g_TestStore, "reused", 0, 1024, 100, RenderFormat_Rgba8);
    ExpectEq(reused, first);
    ExpectEq(blocks.blockCount, blockCount);
    Expect(!blocks.freeList);
    testFreeTextureStore(&blocks);
}

Test(TextureStoreGrowAtlas)
{
    BlockAllocator blocks = testInitTextureStore();
    Require(texInit(&g_TestStore, &blocks));
    u32 atlas = texCreate(&g_TestStore, "font atlas", 0, 1024, 1024, RenderFormat_R8);
    Require(atlas != RENDER_WHITE_TEXTURE);
    texGetRow(&g_TestStore, atlas, 1023)[1023] = 9;
    texDestroy(&g_TestStore, atlas);
    u32 bigger = texCreate(&g_TestStore, "font atlas", 0, 2048, 2048, RenderFormat_R8);
    ExpectEq(bigger, atlas);
    ExpectEq(g_TestStore.slots[bigger].info.width, 2048);
    ExpectEq(g_TestStore.slots[bigger].info.blockCount, 67);
    ExpectEq(blocks.blockCount, 1 + 67);
    ExpectEq(texGetRow(&g_TestStore, bigger, 2047)[2047], 0);
    testFreeTextureStore(&blocks);
}

Test(TextureStoreRowTooWide)
{
    BlockAllocator blocks = testInitTextureStore();
    Require(texInit(&g_TestStore, &blocks));
    u32 widest = (u32)((blocks.blockSize - sizeof(TextureBlock)) / sizeof(u32));
    ExpectEq(widest, 16382);
    ExpectEq(texCreate(&g_TestStore, "too wide", 0, widest + 1, 2, RenderFormat_Rgba8), RENDER_WHITE_TEXTURE);
    ExpectEq(blocks.blockCount, 1);
    u32 texture = texCreate(&g_TestStore, "widest", 0, widest, 2, RenderFormat_Rgba8);
    Require(texture != RENDER_WHITE_TEXTURE);
    ExpectEq(g_TestStore.slots[texture].rowsPerBlock, 1);
    ExpectEq(g_TestStore.slots[texture].info.blockCount, 2);
    testFreeTextureStore(&blocks);
}

Test(TextureStoreSlotsRunOut)
{
    BlockAllocator blocks = testInitTextureStore();
    Require(texInit(&g_TestStore, &blocks));
    for (u32 texture = 1; texture < RENDER_MAX_TEXTURES; texture += 1)
    {
        ExpectEq(texCreate(&g_TestStore, "pixel", 0, 1, 1, RenderFormat_R8), texture);
    }
    ExpectEq(texCreate(&g_TestStore, "pixel", 0, 1, 1, RenderFormat_R8), RENDER_WHITE_TEXTURE);
    ExpectEq(g_TestStore.slotCount, RENDER_MAX_TEXTURES);
    testFreeTextureStore(&blocks);
}
