#pragma once

#include "Base.h"
#include "Renderer.h"

// Growable R8 atlas: packs blocks of pixels into one texture (rCreateGrowableAtlas).

// NOTE: Blocks are packed in shelves: rows as tall as their tallest block, one below the other. Growing adds room below
// them, so blocks keep their place in pixels, but their UVs change.
typedef struct Atlas
{
    u32 texture;
    i32 width;
    i32 height;
    i32 shelfX;
    i32 shelfY;
    i32 shelfHeight;
} Atlas;

// NOTE: name is a static string, kept with the texture. Returns 0 when the texture can't be created.
b32 atlCreate(Atlas* atlas, const char* name, i32 width, i32 height, i32 maxHeight);
// NOTE: Copies w * h pixels into the atlas; rect is where they went. Returns 0 when they don't fit until it grows.
b32 atlAdd(Atlas* atlas, i32 width, i32 height, const u8* pixels, DrawRect* rect);
// NOTE: Doubles the height. A DrawList from before it is stale. Returns 0 at the maximum height or out of memory.
b32 atlGrow(Atlas* atlas);
