#pragma once

#include "Base.h"
#include "Platform.h"
#include "Renderer.h"

// NOTE: Runs at a fixed step. Returns nonzero while the app needs ticks and redraws (an animation, a running job).
b32 appUpdate(PlatformInput* input, f32 dt);
void appRender(DrawList* list, u32 width, u32 height);
