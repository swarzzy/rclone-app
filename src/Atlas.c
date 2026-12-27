#include "Atlas.h"

b32 atlCreate(Atlas* atlas, const char* name, i32 width, i32 height, i32 maxHeight)
{
    u32 texture = rCreateGrowableAtlas(name, (u32)width, (u32)height, (u32)maxHeight);
    Atlas result =
    {
        .texture = texture,
        .width = width,
        .height = height,
    };
    *atlas = result;
    return result.texture != RENDER_WHITE_TEXTURE;
}

b32 atlAdd(Atlas* atlas, i32 width, i32 height, const u8* pixels, DrawRect* rect)
{
    // NOTE: A pixel of gap right of and below every block, so bilinear filtering at a quad's edge doesn't pick up the
    // neighbor. Also at the atlas's bottom edge: a growth step puts blocks below it.
    if (atlas->shelfX + width >= atlas->width)
    {
        atlas->shelfY += atlas->shelfHeight + 1;
        atlas->shelfX = 0;
        atlas->shelfHeight = 0;
    }

    if (atlas->shelfX + width >= atlas->width || atlas->shelfY + height >= atlas->height)
    {
        return 0;
    }

    DrawRect result =
    {
        .x0 = atlas->shelfX,
        .y0 = atlas->shelfY,
        .x1 = atlas->shelfX + width,
        .y1 = atlas->shelfY + height,
    };
    rUpdateAtlas(atlas->texture, result, pixels);
    atlas->shelfX += width + 1;
    atlas->shelfHeight = iMax(atlas->shelfHeight, height);
    *rect = result;
    return 1;
}

b32 atlGrow(Atlas* atlas)
{
    i32 newHeight = atlas->height * 2;
    b32 hasGrown = rGrowAtlas(atlas->texture, (u32)newHeight);
    if (!hasGrown)
    {
        return 0;
    }
    atlas->height = newHeight;
    return 1;
}
