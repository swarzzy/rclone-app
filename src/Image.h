#pragma once

#include "Base.h"
#include "Memory.h"

typedef struct Image
{
    u32* pixels; // NOTE: RGBA in DrawColor byte order, alpha not premultiplied.
    u32 width;
    u32 height;
} Image;

// Decodes a PNG file's bytes. The pixels are pushed on stack; decoding uses scratch, which is rewound. Returns 0 and
// pushes nothing when stb_image can't read it or it doesn't fit.
b32 imgDecodePng(MemoryStack* stack, MemoryStack* scratch, Str8 file, Image* image);
// Same for a PNG on disk. Also returns 0 when the file is missing.
b32 imgLoadPng(MemoryStack* stack, MemoryStack* scratch, Str8 path, Image* image);
// Writes image to a PNG file, encoding on scratch, which is rewound. Returns 0 when encoding or writing fails.
b32 imgWritePng(MemoryStack* scratch, Str8 path, const Image* image);
