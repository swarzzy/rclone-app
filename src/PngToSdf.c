// png-to-sdf: turns the shape in a PNG's alpha channel into a distance field PNG for the UI atlas (Sdf.h).
//
// Usage: png-to-sdf.exe <in.png> <out.png>
// Each side of the input must be a multiple of 16. The output is 16 times smaller plus 8 pixels of padding on each side, so
// a 768x768 PNG makes a 64x64 icon.

#include "ToolPlatform.c"

#include "Memory.c"
#include "Image.c"
#include "Sdf.c"

#define MM_SCOPE_NAME "png-to-sdf"
#define TOOL_STACK_SIZE Gigabytes(4) // NOTE: Reserved address space; only what the image needs is committed.

int main(int argCount, char** args)
{
    if (argCount != 3)
    {
        printf("Usage: png-to-sdf.exe <in.png> <out.png>\n");
        return 1;
    }

    MemoryStack stack = mmStackReserve(TOOL_STACK_SIZE);
    MemoryStack scratch = mmStackReserve(TOOL_STACK_SIZE);
    Image image = {0};
    if (!imgLoadPng(&stack, &scratch, toolGetText(args[1]), &image))
    {
        printf("Can't read %s\n", args[1]);
        return 1;
    }
    Image field = {0};
    if (!sdfCreateFromImage(&stack, &scratch, &image, &field))
    {
        printf("%s is %ux%u: the sides must be multiples of %u, and some pixels must be opaque\n", args[1], image.width,
            image.height, SDF_DOWNSCALE);
        return 1;
    }
    if (!imgWritePng(&scratch, toolGetText(args[2]), &field))
    {
        printf("Can't write %s\n", args[2]);
        return 1;
    }
    return 0;
}

#undef MM_SCOPE_NAME
