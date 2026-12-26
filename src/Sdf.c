#define MM_SCOPE_NAME "SDF"

#include "Sdf.h"
#include "Renderer.h"

#include <math.h>

// NOTE: Squared distance of a pixel with no target pixel found yet. Far above any real one, and any crossing of two parabolas
// is far closer.
#define SDF_FAR 1e12f

// NOTE: Working memory for one line, an item per pixel in each.
typedef struct SdfLine
{
    f64* distances;
    u32* parabolas; // NOTE: Pixels whose parabola is part of the lower envelope, left to right.
    f64* starts; // NOTE: Where each of those parabolas begins to be the lowest.
} SdfLine;

// NOTE: Replaces each squared distance in the line with the smallest of (distance to pixel i)^2 + distances[i]: the lower
// envelope of one parabola per pixel. Felzenszwalb and Huttenlocher, "Distance Transforms of Sampled Functions".
static void sdfTransformLine(f32* squaredDistances, uptr stride, u32 length, SdfLine line)
{
    for (u32 i = 0; i < length; i += 1)
    {
        line.distances[i] = squaredDistances[i * stride];
    }

    u32 last = 0;
    line.parabolas[0] = 0;
    line.starts[0] = -SDF_FAR;
    for (u32 i = 1; i < length; i += 1)
    {
        f64 height = line.distances[i] + (f64)i * (f64)i;
        for (;;)
        {
            f64 other = (f64)line.parabolas[last];
            f64 otherHeight = line.distances[line.parabolas[last]] + other * other;
            f64 crossing = (height - otherHeight) / (2.0 * ((f64)i - other));
            // NOTE: Always true for the first parabola.
            if (crossing > line.starts[last])
            {
                last += 1;
                line.parabolas[last] = i;
                line.starts[last] = crossing;
                break;
            }
            last -= 1;
        }
    }

    u32 current = 0;
    for (u32 i = 0; i < length; i += 1)
    {
        while (current < last && line.starts[current + 1] < (f64)i)
        {
            current += 1;
        }
        f64 offset = (f64)i - (f64)line.parabolas[current];
        squaredDistances[i * stride] = (f32)(offset * offset + line.distances[line.parabolas[current]]);
    }
}

static void sdfTransform(f32* squaredDistances, u32 width, u32 height, SdfLine line)
{
    for (u32 x = 0; x < width; x += 1)
    {
        sdfTransformLine(squaredDistances + x, width, height, line);
    }
    for (u32 y = 0; y < height; y += 1)
    {
        sdfTransformLine(squaredDistances + (uptr)y * width, 1, width, line);
    }
}

static void sdfWriteTexels(const f32* toInside, const f32* toOutside, u32 paddedWidth, Image* field)
{
    for (u32 y = 0; y < field->height; y += 1)
    {
        for (u32 x = 0; x < field->width; x += 1)
        {
            f64 sum = 0.0;
            for (u32 i = 0; i < SDF_DOWNSCALE * SDF_DOWNSCALE; i += 1)
            {
                uptr row = (uptr)y * SDF_DOWNSCALE + i / SDF_DOWNSCALE;
                uptr pixel = row * paddedWidth + (uptr)x * SDF_DOWNSCALE + i % SDF_DOWNSCALE;
                // NOTE: Distances go between pixel centers; the outline is half a pixel before the nearest one on the other side.
                sum += toOutside[pixel] > 0.0f ? sqrt(toOutside[pixel]) - 0.5 : 0.5 - sqrt(toInside[pixel]);
            }
            f64 texels = sum / (SDF_DOWNSCALE * SDF_DOWNSCALE) / SDF_DOWNSCALE;
            f64 value = floor(128.0 + texels * RENDER_DISTANCE_PER_TEXEL + 0.5);
            u8 gray = (u8)fmax(0.0, fmin(value, 255.0));
            field->pixels[(uptr)y * field->width + x] = DrawColor(gray, gray, gray, 255);
        }
    }
}

b32 sdfCreateFromImage(MemoryStack* stack, MemoryStack* scratch, const Image* image, Image* field)
{
    Assert(stack != scratch);
    if (image->width % SDF_DOWNSCALE != 0 || image->height % SDF_DOWNSCALE != 0)
    {
        return 0;
    }

    Image result =
    {
        .width = image->width / SDF_DOWNSCALE + 2 * SDF_PADDING,
        .height = image->height / SDF_DOWNSCALE + 2 * SDF_PADDING,
    };
    u32 paddedWidth = result.width * SDF_DOWNSCALE;
    u32 paddedHeight = result.height * SDF_DOWNSCALE;
    u32 longestSide = paddedWidth > paddedHeight ? paddedWidth : paddedHeight;
    uptr pixelCount = (uptr)paddedWidth * paddedHeight;

    MemoryStackMark stackMark = mmStackGetMarkNamed(stack, "distance field");
    MemoryStackMark scratchMark = mmStackGetMarkNamed(scratch, "distance transform");
    result.pixels = mmStackPushAligned(stack, (uptr)result.width * result.height * sizeof(u32), _Alignof(u32));
    f32* toInside = mmStackPush(scratch, pixelCount * sizeof(f32));
    f32* toOutside = mmStackPush(scratch, pixelCount * sizeof(f32));
    SdfLine line =
    {
        .distances = mmStackPush(scratch, longestSide * sizeof(f64)),
        .parabolas = mmStackPush(scratch, longestSide * sizeof(u32)),
        .starts = mmStackPush(scratch, longestSide * sizeof(f64)),
    };

    b32 isShapeEmpty = 1;
    b32 hasMemory = result.pixels && toInside && toOutside && line.distances && line.parabolas && line.starts;
    if (hasMemory)
    {
        for (uptr i = 0; i < pixelCount; i += 1)
        {
            toInside[i] = SDF_FAR;
            toOutside[i] = 0.0f;
        }
        uptr margin = SDF_PADDING * SDF_DOWNSCALE;
        for (u32 y = 0; y < image->height; y += 1)
        {
            for (u32 x = 0; x < image->width; x += 1)
            {
                u32 alpha = image->pixels[(uptr)y * image->width + x] >> 24;
                if (alpha >= 128)
                {
                    uptr pixel = (y + margin) * paddedWidth + x + margin;
                    toInside[pixel] = 0.0f;
                    toOutside[pixel] = SDF_FAR;
                    isShapeEmpty = 0;
                }
            }
        }
    }

    b32 ok = hasMemory && !isShapeEmpty;
    if (ok)
    {
        sdfTransform(toInside, paddedWidth, paddedHeight, line);
        sdfTransform(toOutside, paddedWidth, paddedHeight, line);
        sdfWriteTexels(toInside, toOutside, paddedWidth, &result);
        *field = result;
    }
    mmStackRewind(scratch, scratchMark);
    if (!ok)
    {
        mmStackRewind(stack, stackMark);
    }
    return ok;
}

#undef MM_SCOPE_NAME
