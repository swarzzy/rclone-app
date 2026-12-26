#define MM_SCOPE_NAME "UI"

#include "UiAtlas.h"
#include "Atlas.h"
#include "Image.h"
#include "Platform.h"
#include "Strings.h"

#include <string.h>

#define UI_ATLAS_WIDTH 512
#define UI_ATLAS_HEIGHT 512
#define UI_MAX_ATLAS_HEIGHT 8192
#define UI_SPRITE_PADDING 8 // NOTE: Texels of distance field around the shape's box, in every PNG.
#define UI_SPRITE_IMAGE_SIZE 64 // NOTE: A PNG's side, padding included.

typedef struct UiAtlas
{
    Atlas atlas;
    Sprite sprites[UiSprite_Count];
} UiAtlas;

static UiAtlas g_UiAtlas;

static b32 uiLoadSprite(MemoryStack* stack, MemoryStack* scratch, Str8 path, Sprite* sprite)
{
    Image image = {0};
    if (!path.data || !imgLoadPng(stack, scratch, path, &image))
    {
        return 0;
    }
    if (image.width != UI_SPRITE_IMAGE_SIZE || image.height != UI_SPRITE_IMAGE_SIZE)
    {
        return 0;
    }

    // NOTE: The atlas takes one byte per pixel: pack the R channel at the start of the image's own memory.
    u8* distances = (u8*)image.pixels;
    for (u32 i = 0; i < UI_SPRITE_IMAGE_SIZE * UI_SPRITE_IMAGE_SIZE; i += 1)
    {
        distances[i] = distances[i * sizeof(u32)];
    }

    DrawRect rect = {0};
    while (!atlAdd(&g_UiAtlas.atlas, UI_SPRITE_IMAGE_SIZE, UI_SPRITE_IMAGE_SIZE, distances, &rect))
    {
        if (!atlGrow(&g_UiAtlas.atlas))
        {
            return 0;
        }
    }

    Sprite result =
    {
        .texture = g_UiAtlas.atlas.texture,
        .rect =
        {
            .x0 = rect.x0 + UI_SPRITE_PADDING,
            .y0 = rect.y0 + UI_SPRITE_PADDING,
            .x1 = rect.x1 - UI_SPRITE_PADDING,
            .y1 = rect.y1 - UI_SPRITE_PADDING,
        },
        .padding = UI_SPRITE_PADDING,
        .shader = DrawShader_DistanceField,
    };
    *sprite = result;
    return 1;
}

static void uiLoadSprites(MemoryStack* stack, MemoryStack* scratch, Str8 exeDirectory)
{
    static const char* names[UiSprite_Count] =
    {
        [UiSprite_Folder] = "folder.png",
        [UiSprite_File] = "file.png",
        [UiSprite_Cloud] = "cloud.png",
        [UiSprite_Arrows] = "arrows.png",
        [UiSprite_Maximize] = "maximize.png",
        [UiSprite_Close] = "close.png",
    };
    for (u32 i = UiSprite_None + 1; i < UiSprite_Count; i += 1)
    {
        MemoryStackMark mark = mmStackGetMarkNamed(stack, "UI sprite");
        Str8 name =
        {
            .data = (u8*)names[i],
            .size = strlen(names[i]),
        };
        Str8 path = str8Concat(stack, str8Concat(stack, exeDirectory, Str8Lit("assets/icons/")), name);
        if (!uiLoadSprite(stack, scratch, path, &g_UiAtlas.sprites[i]))
        {
            LogError("can't load the icon %s", names[i]);
        }
        mmStackRewind(stack, mark);
    }
}

void uiLoadAtlas(MemoryStack* stack, MemoryStack* scratch, Str8 exeDirectory)
{
    if (!atlCreate(&g_UiAtlas.atlas, "UI atlas", UI_ATLAS_WIDTH, UI_ATLAS_HEIGHT, UI_MAX_ATLAS_HEIGHT))
    {
        LogError("can't create the UI atlas");
        return;
    }
    uiLoadSprites(stack, scratch, exeDirectory);
}

const Sprite* uiGetSprite(UiSprite sprite)
{
    return &g_UiAtlas.sprites[sprite];
}

#undef MM_SCOPE_NAME
