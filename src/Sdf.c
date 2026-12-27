// Distance field of an image's shape. Included by png-to-sdf (PngToSdf.c) and the unit tests.

#include "Renderer.h"

#include <math.h>
#include <stdlib.h>

#define SDF_DOWNSCALE 16 // NOTE: Image pixels per distance field texel, on each axis.
#define SDF_PADDING 8 // NOTE: Texels added on each side: the UI atlas's UI_SPRITE_PADDING.
#define SDF_INSIDE_ALPHA 128
#define SDF_RANGE (128 / RENDER_DISTANCE_PER_TEXEL * SDF_DOWNSCALE) // NOTE: Image pixels; a byte holds no larger distance.

// NOTE: The shape is where alpha is at least SDF_INSIDE_ALPHA; its colors don't matter.
static b32 sdfIsInside(const u8* rgba, i32 width, i32 height, i32 x, i32 y)
{
    return x >= 0 && x < width && y >= 0 && y < height && rgba[(y * width + x) * 4 + 3] >= SDF_INSIDE_ALPHA;
}

// NOTE: rgba is 4 bytes per pixel. The sides must be multiples of SDF_DOWNSCALE. The field is one byte per texel, as
// DrawShader_DistanceField takes it: 128 on the outline and RENDER_DISTANCE_PER_TEXEL more per texel inside. Its sides are the
// image's divided by SDF_DOWNSCALE, plus the padding. The caller frees it.
static u8* sdfCreateField(const u8* rgba, i32 width, i32 height, i32* fieldWidth, i32* fieldHeight)
{
    *fieldWidth = width / SDF_DOWNSCALE + 2 * SDF_PADDING;
    *fieldHeight = height / SDF_DOWNSCALE + 2 * SDF_PADDING;
    u8* field = malloc((uptr)*fieldWidth * *fieldHeight);
    for (i32 texel = 0; texel < *fieldWidth * *fieldHeight; texel += 1)
    {
        // NOTE: The texel's center, a corner between four image pixels. Finds the nearest pixel on the other side of the
        // outline.
        i32 centerX = (texel % *fieldWidth - SDF_PADDING) * SDF_DOWNSCALE + SDF_DOWNSCALE / 2;
        i32 centerY = (texel / *fieldWidth - SDF_PADDING) * SDF_DOWNSCALE + SDF_DOWNSCALE / 2;
        b32 isCenterInside = sdfIsInside(rgba, width, height, centerX, centerY);
        i32 nearestSquared = SDF_RANGE * SDF_RANGE;
        for (i32 y = centerY - SDF_RANGE; y < centerY + SDF_RANGE; y += 1)
        {
            for (i32 x = centerX - SDF_RANGE; x < centerX + SDF_RANGE; x += 1)
            {
                // NOTE: To the pixel's nearest corner.
                i32 distanceX = x < centerX ? centerX - x - 1 : x - centerX;
                i32 distanceY = y < centerY ? centerY - y - 1 : y - centerY;
                i32 distanceSquared = distanceX * distanceX + distanceY * distanceY;
                if (distanceSquared < nearestSquared && sdfIsInside(rgba, width, height, x, y) != isCenterInside)
                {
                    nearestSquared = distanceSquared;
                }
            }
        }

        f64 distance = sqrt(nearestSquared) / SDF_DOWNSCALE * RENDER_DISTANCE_PER_TEXEL;
        f64 value = 128.0 + (isCenterInside ? distance : -distance);
        field[texel] = (u8)fmin(value + 0.5, 255.0);
    }
    return field;
}
