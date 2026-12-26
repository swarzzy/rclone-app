// Distance field of an image's shape. Included by png-to-sdf (PngToSdf.c) and the unit tests.

#include "Renderer.h"

#include <math.h>
#include <stdlib.h>

#define SDF_DOWNSCALE 16 // NOTE: Image pixels per distance field texel, on each axis.
#define SDF_PADDING 8 // NOTE: Texels added on each side: the UI atlas's UI_SPRITE_PADDING.
// NOTE: Squared distance of a pixel with no target pixel found yet. Far above any real one, and any crossing of two parabolas
// is far closer.
#define SDF_FAR 1e12

// NOTE: Replaces each squared distance in the line with the smallest of (distance to pixel i)^2 + distances[i]: the lower
// envelope of one parabola per pixel. Felzenszwalb and Huttenlocher, "Distance Transforms of Sampled Functions".
static void sdfTransformLine(f64* squaredDistances, i32 stride, i32 length)
{
    f64* distances = malloc(length * sizeof(f64));
    i32* parabolas = malloc(length * sizeof(i32)); // NOTE: Pixels whose parabola is part of the envelope, left to right.
    f64* starts = malloc(length * sizeof(f64)); // NOTE: Where each of those parabolas begins to be the lowest.
    for (i32 i = 0; i < length; i += 1)
    {
        distances[i] = squaredDistances[i * stride];
    }

    i32 last = 0;
    parabolas[0] = 0;
    starts[0] = -SDF_FAR;
    for (i32 i = 1; i < length; i += 1)
    {
        for (;;)
        {
            i32 other = parabolas[last];
            f64 heightDifference = distances[i] + (f64)i * i - distances[other] - (f64)other * other;
            f64 crossing = heightDifference / (2.0 * (i - other));
            // NOTE: Always true for the first parabola.
            if (crossing > starts[last])
            {
                last += 1;
                parabolas[last] = i;
                starts[last] = crossing;
                break;
            }
            last -= 1;
        }
    }

    i32 current = 0;
    for (i32 i = 0; i < length; i += 1)
    {
        while (current < last && starts[current + 1] < i)
        {
            current += 1;
        }
        f64 offset = i - parabolas[current];
        squaredDistances[i * stride] = offset * offset + distances[parabolas[current]];
    }
    free(starts);
    free(parabolas);
    free(distances);
}

static void sdfTransform(f64* squaredDistances, i32 width, i32 height)
{
    for (i32 x = 0; x < width; x += 1)
    {
        sdfTransformLine(squaredDistances + x, width, height);
    }
    for (i32 y = 0; y < height; y += 1)
    {
        sdfTransformLine(squaredDistances + y * width, 1, width);
    }
}

// NOTE: rgba is 4 bytes per pixel; the shape is where alpha is at least 128, its colors don't matter. The sides must be
// multiples of SDF_DOWNSCALE. The field is one byte per texel, as DrawShader_DistanceField takes it: 128 on the outline and
// RENDER_DISTANCE_PER_TEXEL more per texel inside. Its sides are the image's divided by SDF_DOWNSCALE, plus the padding. The
// caller frees it.
static u8* sdfCreateField(const u8* rgba, i32 width, i32 height, i32* fieldWidth, i32* fieldHeight)
{
    *fieldWidth = width / SDF_DOWNSCALE + 2 * SDF_PADDING;
    *fieldHeight = height / SDF_DOWNSCALE + 2 * SDF_PADDING;
    i32 paddedWidth = *fieldWidth * SDF_DOWNSCALE;
    i32 paddedHeight = *fieldHeight * SDF_DOWNSCALE;
    i32 margin = SDF_PADDING * SDF_DOWNSCALE;

    f64* toInside = malloc((uptr)paddedWidth * paddedHeight * sizeof(f64));
    f64* toOutside = malloc((uptr)paddedWidth * paddedHeight * sizeof(f64));
    for (i32 y = 0; y < paddedHeight; y += 1)
    {
        for (i32 x = 0; x < paddedWidth; x += 1)
        {
            i32 imageX = x - margin;
            i32 imageY = y - margin;
            b32 isInImage = imageX >= 0 && imageX < width && imageY >= 0 && imageY < height;
            b32 isInside = isInImage && rgba[(imageY * width + imageX) * 4 + 3] >= 128;
            toInside[y * paddedWidth + x] = isInside ? 0.0 : SDF_FAR;
            toOutside[y * paddedWidth + x] = isInside ? SDF_FAR : 0.0;
        }
    }
    sdfTransform(toInside, paddedWidth, paddedHeight);
    sdfTransform(toOutside, paddedWidth, paddedHeight);

    u8* field = malloc((uptr)*fieldWidth * *fieldHeight);
    for (i32 texel = 0; texel < *fieldWidth * *fieldHeight; texel += 1)
    {
        i32 left = texel % *fieldWidth * SDF_DOWNSCALE;
        i32 top = texel / *fieldWidth * SDF_DOWNSCALE;
        f64 sum = 0.0;
        for (i32 i = 0; i < SDF_DOWNSCALE * SDF_DOWNSCALE; i += 1)
        {
            i32 pixel = (top + i / SDF_DOWNSCALE) * paddedWidth + left + i % SDF_DOWNSCALE;
            // NOTE: Distances go between pixel centers; the outline is half a pixel before the nearest one on the other side.
            sum += toOutside[pixel] > 0.0 ? sqrt(toOutside[pixel]) - 0.5 : 0.5 - sqrt(toInside[pixel]);
        }
        f64 distance = sum / (SDF_DOWNSCALE * SDF_DOWNSCALE) / SDF_DOWNSCALE;
        f64 value = floor(128.0 + distance * RENDER_DISTANCE_PER_TEXEL + 0.5);
        field[texel] = (u8)fmax(0.0, fmin(value, 255.0));
    }
    free(toOutside);
    free(toInside);
    return field;
}
