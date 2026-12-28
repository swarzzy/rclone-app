#define MM_SCOPE_NAME "Image"

#include "Image.h"
#include "Platform.h"

#include <string.h>

// NOTE: stb_image and stb_image_write allocate from this stack while imgLoadPng or imgWritePng runs; free is a no-op and
// the stack is rewound after.
static MemoryStack* g_ImageScratch;

static void* imgAlloc(uptr size)
{
    return mmStackPush(g_ImageScratch, size);
}

static void* imgRealloc(void* old, uptr oldSize, uptr newSize)
{
    void* result = mmStackPush(g_ImageScratch, newSize);
    if (result && old)
    {
        memcpy(result, old, oldSize < newSize ? oldSize : newSize);
    }
    return result;
}

#define STBI_MALLOC(size) imgAlloc(size)
#define STBI_REALLOC_SIZED(p, oldSize, newSize) imgRealloc(p, oldSize, newSize)
#define STBI_FREE(p) ((void)(p))
#define STBI_ASSERT(c) Assert(c)
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STB_IMAGE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#endif
#include <stb/stb_image.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

#define STBIW_MALLOC(size) imgAlloc(size)
#define STBIW_REALLOC_SIZED(p, oldSize, newSize) imgRealloc(p, oldSize, newSize)
#define STBIW_FREE(p) ((void)(p))
#define STBIW_ASSERT(c) Assert(c)
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#endif
#include <stb/stb_image_write.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

b32 imgDecodePng(MemoryStack* stack, MemoryStack* scratch, Str8 file, Image* image)
{
    Assert(stack != scratch);
    if (file.size > 0x7FFFFFFF)
    {
        return 0;
    }

    MemoryStackMark scratchMark = mmStackGetMarkNamed(scratch, "PNG decoding");
    b32 isDecoded = 0;

    g_ImageScratch = scratch;
    int width = 0;
    int height = 0;
    int channels = 0;
    u8* decoded = stbi_load_from_memory(file.data, (int)file.size, &width, &height, &channels, 4);
    g_ImageScratch = 0;
    if (decoded)
    {
        uptr size = (uptr)width * (uptr)height * sizeof(u32);
        mmStackGetMarkNamed(stack, "image pixels");
        u32* pixels = mmStackPushAligned(stack, size, _Alignof(u32));
        if (pixels)
        {
            memcpy(pixels, decoded, size);
            image->pixels = pixels;
            image->width = (u32)width;
            image->height = (u32)height;
            isDecoded = 1;
        }
    }

    mmStackRewind(scratch, scratchMark);
    return isDecoded;
}

b32 imgLoadPng(MemoryStack* stack, MemoryStack* scratch, Str8 path, Image* image)
{
    Assert(stack != scratch);

    MemoryStackMark scratchMark = mmStackGetMark(scratch);
    SysReadFileResult file = sysReadFile(scratch, path);
    b32 isDecoded = file.wasRead && imgDecodePng(stack, scratch, file.data, image);

    mmStackRewind(scratch, scratchMark);
    return isDecoded;
}

// NOTE: stb_image_write encodes the whole PNG, hands it over in one call, then frees it, which is a no-op here.
static void imgTakePng(void* context, void* data, int size)
{
    Str8* png = context;
    png->data = data;
    png->size = (uptr)size;
}

b32 imgWritePng(MemoryStack* scratch, Str8 path, const Image* image)
{
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "PNG encoding");

    g_ImageScratch = scratch;

    Str8 png = {0};
    int stride = (int)(image->width * sizeof(u32));
    int isEncoded = stbi_write_png_to_func(imgTakePng, &png, (int)image->width, (int)image->height, 4, image->pixels, stride);
    g_ImageScratch = 0;

    b32 isWritten = isEncoded && png.size > 0 && sysWriteFile(scratch, path, png);
    mmStackRewind(scratch, mark);
    return isWritten;
}

#undef MM_SCOPE_NAME
