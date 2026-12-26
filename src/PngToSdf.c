// png-to-sdf: turns the shape in a PNG's alpha channel into a distance field PNG for the UI atlas (Sdf.c).
//
// Usage: png-to-sdf.exe <in.png> <out.png>
// Each side of the input must be a multiple of 16. The output is 16 times smaller plus 8 pixels of padding on each side, so
// a 768x768 PNG makes a 64x64 icon.

#include "Sdf.c"

#include <stdio.h>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#endif
#include <stb/stb_image.h>
#include <stb/stb_image_write.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

int main(int argCount, char** args)
{
    if (argCount != 3)
    {
        printf("Usage: png-to-sdf.exe <in.png> <out.png>\n");
        return 1;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    u8* rgba = stbi_load(args[1], &width, &height, &channels, 4);
    if (!rgba)
    {
        printf("Can't read %s\n", args[1]);
        return 1;
    }
    if (width % SDF_DOWNSCALE != 0 || height % SDF_DOWNSCALE != 0)
    {
        printf("%s is %dx%d: the sides must be multiples of %d\n", args[1], width, height, SDF_DOWNSCALE);
        return 1;
    }

    i32 fieldWidth = 0;
    i32 fieldHeight = 0;
    u8* field = sdfCreateField(rgba, width, height, &fieldWidth, &fieldHeight);
    int wasWritten = stbi_write_png(args[2], fieldWidth, fieldHeight, 1, field, fieldWidth);
    if (!wasWritten)
    {
        printf("Can't write %s\n", args[2]);
        return 1;
    }
    return 0;
}
