#include "Atlas.h"

b32 atlCreate(Atlas* atlas, const char* name, i32 width, i32 height, i32 maxHeight)
{
    Atlas result =
    {
        .texture = rCreateGrowableAtlas(name, (u32)width, (u32)height, (u32)maxHeight),
        .width = width,
        .height = height,
    };
    *atlas = result;
    return result.texture != RENDER_WHITE_TEXTURE;
}

b32 atlAdd(Atlas* atlas, i32 w, i32 h, const u8* pixels, DrawRect* rect)
{
    // NOTE: A pixel of gap right of and below every block, so bilinear filtering at a quad's edge doesn't pick up the
    // neighbour. Also at the atlas's bottom edge: a growth step puts blocks below it.
    if (atlas->shelfX + w >= atlas->width)
    {
        atlas->shelfY += atlas->shelfHeight + 1;
        atlas->shelfX = 0;
        atlas->shelfHeight = 0;
    }

    if (atlas->shelfX + w >= atlas->width || atlas->shelfY + h >= atlas->height)
    {
        return 0;
    }

    DrawRect result =
    {
        .x0 = atlas->shelfX,
        .y0 = atlas->shelfY,
        .x1 = atlas->shelfX + w,
        .y1 = atlas->shelfY + h,
    };
    rUpdateAtlas(atlas->texture, result, pixels);
    atlas->shelfX += w + 1;
    atlas->shelfHeight = iMax(atlas->shelfHeight, h);
    *rect = result;
    return 1;
}

b32 atlGrow(Atlas* atlas)
{
    i32 newHeight = atlas->height * 2;
    if (!rGrowAtlas(atlas->texture, (u32)newHeight))
    {
        return 0;
    }
    atlas->height = newHeight;
    return 1;
}
