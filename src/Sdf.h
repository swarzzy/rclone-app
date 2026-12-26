#pragma once

#include "Image.h"

// Turns an image into a distance field, as DrawShader_DistanceField takes it (Renderer.h). Used by png-to-sdf.

#define SDF_DOWNSCALE 16 // NOTE: Image pixels per distance field texel, on each axis.
#define SDF_PADDING 8 // NOTE: Texels added on each side: the UI atlas's UI_SPRITE_PADDING.

// The shape is where the image's alpha is at least 128; its colors don't matter. The field is opaque gray, pushed on stack:
// 128 on the outline and RENDER_DISTANCE_PER_TEXEL more per texel inside. Its sides are the image's divided by
// SDF_DOWNSCALE, plus the padding. Works on scratch, 8 bytes per padded image pixel, which is rewound. Returns 0 and pushes
// nothing when a side isn't a multiple of SDF_DOWNSCALE, the shape is empty or it doesn't fit.
b32 sdfCreateFromImage(MemoryStack* stack, MemoryStack* scratch, const Image* image, Image* field);
