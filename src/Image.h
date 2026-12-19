#pragma once

#include "Base.h"
#include "Memory.h"

typedef struct Image
{
    u32* pixels; // NOTE: RGBA in DrawColor byte order, alpha not premultiplied.
    u32 width;
    u32 height;
} Image;

// Loads a PNG file. The pixels are pushed on stack; decoding uses scratch, which is rewound. Returns 0 and
// pushes nothing when the file is missing, isn't a PNG stb_image can read, or doesn't fit.
b32 imgLoadPng(MemoryStack* stack, MemoryStack* scratch, Str8 path, Image* image);
// Writes image to a PNG file, encoding on scratch, which is rewound. Returns 0 when encoding or writing fails.
b32 imgWritePng(MemoryStack* scratch, Str8 path, const Image* image);
