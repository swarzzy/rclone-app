// svg-to-png: renders an SVG to a PNG with a transparent background.
//
// Usage: svg-to-png.exe <in.svg> <out.png> <height>
// height is in pixels; the width follows from the SVG's aspect ratio. nanosvg reads paths, basic shapes, strokes and
// gradients, but no text, masks, clip paths or <use>.

#include "Base.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#pragma warning(disable : 4702) // NOTE: Unreachable code in nanosvg.h; level 0 leaves code generation warnings on.
#endif
#include <nanosvg/nanosvg.h>
#include <nanosvg/nanosvgrast.h>
#include <stb/stb_image_write.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

#define SVG_DPI 96.0f

int main(int argCount, char** args)
{
    int height = argCount == 4 ? atoi(args[3]) : 0;
    if (height < 1)
    {
        printf("Usage: svg-to-png.exe <in.svg> <out.png> <height>\n");
        return 1;
    }

    NSVGimage* svg = nsvgParseFromFile(args[1], "px", SVG_DPI);
    if (!svg || !svg->shapes)
    {
        printf("Can't read %s, or it has no shapes nanosvg knows\n", args[1]);
        return 1;
    }

    f32 scale = (f32)height / svg->height;
    int width = (int)(svg->width * scale + 0.5f);
    u8* rgba = malloc((uptr)width * height * 4);
    NSVGrasterizer* rasterizer = nsvgCreateRasterizer();
    nsvgRasterize(rasterizer, svg, 0.0f, 0.0f, scale, rgba, width, height, width * 4);
    int wasWritten = stbi_write_png(args[2], width, height, 4, rgba, width * 4);
    if (!wasWritten)
    {
        printf("Can't write %s\n", args[2]);
        return 1;
    }
    return 0;
}
