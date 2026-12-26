// Sprites and the UI atlas (Renderer.h, Atlas.c, UiAtlas.c). Most icons come from assets/icons, so the tests must run from
// the repo root.

#define TEST_SPRITE_IMAGE_BYTE_COUNT (UI_SPRITE_IMAGE_SIZE * UI_SPRITE_IMAGE_SIZE)

static _Alignas(16) u8 g_TestSpriteMemory[Megabytes(1)];
static _Alignas(16) u8 g_TestSpriteScratchMemory[Megabytes(1)];

static void testLoadSprites(i32 atlasHeight, i32 maxAtlasHeight, Str8 exeDirectory)
{
    UiAtlas empty = {0};
    g_UiAtlas = empty;
    MemoryStack stack = mmStackCreate(g_TestSpriteMemory, sizeof(g_TestSpriteMemory));
    MemoryStack scratch = mmStackCreate(g_TestSpriteScratchMemory, sizeof(g_TestSpriteScratchMemory));
    Expect(atlCreate(&g_UiAtlas.atlas, "UI atlas", 200, atlasHeight, maxAtlasHeight));
    uiLoadSprites(&stack, &scratch, exeDirectory);
    ExpectEq(stack.used, 0);
    ExpectEq(scratch.used, 0);
}

// NOTE: The sprite's texels, padding included, are its PNG's R channel, and no other sprite has them.
static void testExpectSpriteInAtlas(UiSprite id, Image image, u8* isTaken)
{
    const Sprite* sprite = uiGetSprite(id);
    const Atlas* atlas = &g_UiAtlas.atlas;
    ExpectEq(sprite->texture, atlas->texture);
    ExpectEq(sprite->shader, DrawShader_DistanceField);
    ExpectEq(sprite->padding, UI_SPRITE_PADDING);
    i32 left = sprite->rect.x0 - sprite->padding;
    i32 top = sprite->rect.y0 - sprite->padding;
    Require(left >= 0 && top >= 0);
    Require(sprite->rect.x1 + sprite->padding == left + UI_SPRITE_IMAGE_SIZE);
    Require(sprite->rect.y1 + sprite->padding == top + UI_SPRITE_IMAGE_SIZE);
    Require(left + UI_SPRITE_IMAGE_SIZE <= atlas->width && top + UI_SPRITE_IMAGE_SIZE <= atlas->height);

    const u8* atlasPixels = g_TestTextureStore.slots[atlas->texture].atlasPixels;
    b32 hasInside = 0;
    i32 steepest = 0;
    for (i32 i = 0; i < TEST_SPRITE_IMAGE_BYTE_COUNT; i += 1)
    {
        i32 x = i % UI_SPRITE_IMAGE_SIZE;
        i32 y = i / UI_SPRITE_IMAGE_SIZE;
        i32 atlasIndex = (top + y) * atlas->width + left + x;
        Require(atlasPixels[atlasIndex] == (u8)image.pixels[i]);
        Require(!isTaken[atlasIndex]);
        isTaken[atlasIndex] = 1;
        hasInside |= atlasPixels[atlasIndex] > 128;
        // NOTE: The outline stays in the box: the padding is all outside.
        i32 last = UI_SPRITE_IMAGE_SIZE - 1;
        b32 isBorder = x == 0 || y == 0 || x == last || y == last;
        Require(!isBorder || atlasPixels[atlasIndex] < 32);
        if (x > 0)
        {
            i32 step = atlasPixels[atlasIndex] - atlasPixels[atlasIndex - 1];
            steepest = step > steepest ? step : steepest;
        }
    }
    Expect(hasInside);
    // NOTE: The shader relies on the slope. Averaging and rounding in the PNGs put the steepest step a little off.
    Expect(steepest >= RENDER_DISTANCE_PER_TEXEL - 3 && steepest <= RENDER_DISTANCE_PER_TEXEL + 3);
}

static void testExpectFileSpriteInAtlas(UiSprite id, Str8 path, u8* isTaken)
{
    MemoryStack stack = mmStackCreate(g_TestSpriteMemory, sizeof(g_TestSpriteMemory));
    MemoryStack scratch = mmStackCreate(g_TestSpriteScratchMemory, sizeof(g_TestSpriteScratchMemory));
    Image image = {0};
    Require(imgLoadPng(&stack, &scratch, path, &image));
    testExpectSpriteInAtlas(id, image, isTaken);
}

static void testExpectEmbeddedSpriteInAtlas(UiSprite id, const u8* png, uptr pngSize, u8* isTaken)
{
    MemoryStack stack = mmStackCreate(g_TestSpriteMemory, sizeof(g_TestSpriteMemory));
    MemoryStack scratch = mmStackCreate(g_TestSpriteScratchMemory, sizeof(g_TestSpriteScratchMemory));
    Str8 file =
    {
        .data = (u8*)png,
        .size = pngSize,
    };
    Image image = {0};
    Require(imgDecodePng(&stack, &scratch, file, &image));
    testExpectSpriteInAtlas(id, image, isTaken);
}

static void testExpectSpritesInAtlas(void)
{
    static u8 isTaken[200 * 1024];
    memset(isTaken, 0, sizeof(isTaken));
    Require(g_UiAtlas.atlas.height <= 1024);
    testExpectFileSpriteInAtlas(UiSprite_Folder, Str8Lit("assets/icons/folder.png"), isTaken);
    testExpectFileSpriteInAtlas(UiSprite_File, Str8Lit("assets/icons/file.png"), isTaken);
    testExpectFileSpriteInAtlas(UiSprite_Cloud, Str8Lit("assets/icons/cloud.png"), isTaken);
    testExpectFileSpriteInAtlas(UiSprite_Arrows, Str8Lit("assets/icons/arrows.png"), isTaken);
    testExpectEmbeddedSpriteInAtlas(UiSprite_Maximize, g_DebugWindowMaximizePng, sizeof(g_DebugWindowMaximizePng), isTaken);
    testExpectEmbeddedSpriteInAtlas(UiSprite_Close, g_DebugWindowClosePng, sizeof(g_DebugWindowClosePng), isTaken);
}

Test(SpritePush)
{
    // NOTE: Powers of two, so the UVs are exact in release too (/fp:fast).
    u32 texture = rCreateTexture("sprites", 0, 128, 256, RenderFormat_R8);
    Require(texture != RENDER_WHITE_TEXTURE);
    Sprite sprite =
    {
        .texture = texture,
        .rect =
        {
            .x0 = 20,
            .y0 = 40,
            .x1 = 40,
            .y1 = 80,
        },
        .padding = 10,
        .shader = DrawShader_DistanceField,
    };
    DrawRect clip =
    {
        .x0 = 1,
        .y0 = 2,
        .x1 = 300,
        .y1 = 400,
    };
    rListReset(&g_TestDrawList, clip);
    u32 color = DrawColor(1, 2, 3, 4);
    rListPushSprite(&g_TestDrawList, clip, &sprite, 100.0f, 200.0f, 40.0f, 40.0f, color);

    ExpectEq(g_TestDrawList.commandCount, 1);
    ExpectEq(g_TestDrawList.commands[0].texture, texture);
    ExpectEq(g_TestDrawList.commands[0].shader, DrawShader_DistanceField);
    ExpectEq(g_TestDrawList.commands[0].clip.x1, 300);
    ExpectEq(g_TestDrawList.commands[0].indexCount, 6);
    Require(g_TestDrawList.vertexCount == 4);
    // NOTE: 20x40 texels drawn 40x40: the 10 texels of padding are 20 pixels wide and 10 tall.
    DrawVertex topLeft = g_TestDrawList.vertices[0];
    DrawVertex bottomRight = g_TestDrawList.vertices[2];
    Expect(topLeft.position.x == 80.0f && topLeft.position.y == 190.0f);
    Expect(bottomRight.position.x == 160.0f && bottomRight.position.y == 250.0f);
    Expect(topLeft.uv.x == 10.0f / 128.0f && topLeft.uv.y == 30.0f / 256.0f);
    Expect(bottomRight.uv.x == 50.0f / 128.0f && bottomRight.uv.y == 90.0f / 256.0f);
    ExpectEq(topLeft.color, color);
}

Test(UiAtlasLoadsIcons)
{
    testLoadSprites(512, 512, Str8Lit(""));
    ExpectEq(g_UiAtlas.atlas.height, 512);
    testExpectSpritesInAtlas();
    ExpectEq(uiGetSprite(UiSprite_None)->texture, RENDER_WHITE_TEXTURE);
}

Test(UiAtlasGrows)
{
    // NOTE: Shorter than one icon: grows for the first one, then for the second row.
    testLoadSprites(32, 1024, Str8Lit(""));
    ExpectEq(g_UiAtlas.atlas.height, 256);
    testExpectSpritesInAtlas();

    DrawRect clip = {0};
    rListReset(&g_TestDrawList, clip);
    const Sprite* sprite = uiGetSprite(UiSprite_Folder);
    rListPushSprite(&g_TestDrawList, clip, sprite, 0.0f, 0.0f, 20.0f, 20.0f, 0);
    Require(g_TestDrawList.vertexCount == 4);
    Expect(g_TestDrawList.vertices[2].uv.y == (f32)(sprite->rect.y1 + sprite->padding) / 256.0f);
}

Test(UiAtlasFullOrMissingGivesPlaceholder)
{
    // NOTE: Room for one row of three icons.
    testLoadSprites(128, 128, Str8Lit(""));
    Expect(uiGetSprite(UiSprite_Cloud)->texture != RENDER_WHITE_TEXTURE);
    ExpectEq(uiGetSprite(UiSprite_Arrows)->texture, RENDER_WHITE_TEXTURE);

    testLoadSprites(512, 512, Str8Lit("no-such-folder/"));
    // NOTE: The debug overlay's icons need no files.
    Expect(uiGetSprite(UiSprite_Maximize)->texture != RENDER_WHITE_TEXTURE);
    Expect(uiGetSprite(UiSprite_Close)->texture != RENDER_WHITE_TEXTURE);
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiIcon icon =
    {
        .sprite = UiSprite_Folder,
        .size = 20.0f,
        .color = DrawColor(1, 2, 3, 255),
    };
    uiBegin(ui, &input, &g_TestDrawList);
    uiIcon(ui, Str32Lit("Icon"), icon);
    uiEnd(ui);
    ExpectEq(g_TestDrawList.commandCount, 1);
    ExpectEq(g_TestDrawList.commands[0].texture, RENDER_WHITE_TEXTURE);
    Require(g_TestDrawList.vertexCount == 4);
    ExpectEq(g_TestDrawList.vertices[0].color, UI_COLOR_NO_ICON);
    Expect(g_TestDrawList.vertices[2].position.x - g_TestDrawList.vertices[0].position.x == 20.0f);
}
