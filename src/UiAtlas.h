#pragma once

#include "Base.h"
#include "Memory.h"
#include "Renderer.h"

// The UI's sprites: distance fields loaded once into one atlas, shared by every UiContext. They come from
// assets/icons/*.png, but the debug overlay's (Maximize, Close) are compiled into the exe (DebugIcons.h).

typedef enum UiSprite
{
    UiSprite_None,
    UiSprite_Folder,
    UiSprite_File,
    UiSprite_Cloud,
    UiSprite_Arrows,
    UiSprite_Maximize,
    UiSprite_Close,
    UiSprite_Circle, // NOTE: Not an icon: uiDrawBox cuts it into nine slices.
    UiSprite_Count
} UiSprite;

// NOTE: Call once after rInit, before anything is drawn. A PNG holds the distance field in its R channel, as
// DrawShader_DistanceField takes it. A missing or broken one is logged and its sprite keeps texture 0. Both stacks are
// rewound before returning.
void uiLoadAtlas(MemoryStack* stack, MemoryStack* scratch, Str8 exeDirectory);
// NOTE: Texture 0 for UiSprite_None and a sprite that failed to load.
const Sprite* uiGetSprite(UiSprite sprite);
