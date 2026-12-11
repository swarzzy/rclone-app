#include "Image.h"
#include "Platform.h"

#include <string.h>

// NOTE: stb_image allocates from this stack while imgLoadPng runs; free is a no-op and the stack is rewound after.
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

b32 imgLoadPng(MemoryStack* stack, MemoryStack* scratch, Str8 path, Image* image)
{
    Assert(stack != scratch);
    MemoryStackMark scratchMark = mmStackGetMark(scratch);
    b32 ok = 0;
    Str8 file = {0};
    if (platformReadFile(scratch, path, &file) && file.size <= 0x7FFFFFFF)
    {
        g_ImageScratch = scratch;
        int width = 0;
        int height = 0;
        int channels = 0;
        u8* decoded = stbi_load_from_memory(file.data, (int)file.size, &width, &height, &channels, 4);
        g_ImageScratch = 0;
        if (decoded)
        {
            uptr size = (uptr)width * (uptr)height * sizeof(u32);
            u32* pixels = mmStackPushAligned(stack, size, _Alignof(u32));
            if (pixels)
            {
                memcpy(pixels, decoded, size);
                image->pixels = pixels;
                image->width = (u32)width;
                image->height = (u32)height;
                ok = 1;
            }
        }
    }
    mmStackRewind(scratch, scratchMark);
    return ok;
}
