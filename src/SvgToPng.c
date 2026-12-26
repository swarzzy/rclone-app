// svg-to-png: renders an SVG to a PNG with a transparent background.
//
// Usage: svg-to-png.exe <in.svg> <out.png> <height>
// height is in pixels; the width follows from the SVG's aspect ratio. nanosvg reads paths, basic shapes, strokes and
// gradients, but no text, masks, clip paths or <use>.

#include "ToolPlatform.c"

#include "Memory.c"
#include "Image.c"

#include <math.h>
#include <stdlib.h>

// NOTE: nanosvg calls malloc and free itself. Fine here: the tool converts one file and exits.
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#endif
#include <nanosvg/nanosvg.h>
#include <nanosvg/nanosvgrast.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

#define MM_SCOPE_NAME "svg-to-png"
#define TOOL_STACK_SIZE Gigabytes(4) // NOTE: Reserved address space; only what the image needs is committed.
#define TOOL_MAX_SIDE 16384
#define TOOL_SVG_DPI 96.0f // NOTE: For sizes in units like mm.

int main(int argCount, char** args)
{
    i32 height = argCount == 4 ? atoi(args[3]) : 0;
    if (height < 1 || height > TOOL_MAX_SIDE)
    {
        printf("Usage: svg-to-png.exe <in.svg> <out.png> <height>, height from 1 to %d\n", TOOL_MAX_SIDE);
        return 1;
    }

    NSVGimage* svg = nsvgParseFromFile(args[1], "px", TOOL_SVG_DPI);
    if (!svg || !svg->shapes || !(svg->width > 0.0f) || !(svg->height > 0.0f))
    {
        printf("Can't read %s, or it has no shapes nanosvg knows\n", args[1]);
        return 1;
    }
    f32 scale = (f32)height / svg->height;
    f32 width = floorf(svg->width * scale + 0.5f);
    if (width < 1.0f || width > (f32)TOOL_MAX_SIDE)
    {
        printf("%s would be %.0f pixels wide\n", args[1], width);
        return 1;
    }

    MemoryStack stack = mmStackReserve(TOOL_STACK_SIZE);
    MemoryStack scratch = mmStackReserve(TOOL_STACK_SIZE);
    Image image =
    {
        .width = (u32)width,
        .height = (u32)height,
    };
    image.pixels = mmStackPush(&stack, (uptr)image.width * image.height * sizeof(u32));
    NSVGrasterizer* rasterizer = nsvgCreateRasterizer();
    if (!image.pixels || !rasterizer)
    {
        printf("Out of memory\n");
        return 1;
    }
    nsvgRasterize(rasterizer, svg, 0.0f, 0.0f, scale, (u8*)image.pixels, (int)image.width, height, (int)(image.width * sizeof(u32)));

    if (!imgWritePng(&scratch, toolGetText(args[2]), &image))
    {
        printf("Can't write %s\n", args[2]);
        return 1;
    }
    return 0;
}

#undef MM_SCOPE_NAME
