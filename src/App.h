#pragma once

#include "Base.h"
#include "Platform.h"
#include "Renderer.h"

// NOTE: Called once before the first update. systemInfo is valid for the app's life. exeDirectory ends with a
// separator; args are the command line without the exe name. All UTF-8, valid only during the call. Returns 0 when the
// app can't start.
b32 appInit(const SysInfo* systemInfo, Str8 exeDirectory, Str8* args, u32 argCount, b32 isOverlayScript);
// NOTE: Runs at a fixed step. Returns nonzero while the app needs ticks and redraws (an animation, a running job).
b32 appUpdate(SysInput* input, f32 deltaSeconds);
b32 appIsModalOpen(void);
// NOTE: Submits the draw list the last update built. Call between rBeginFrame and rEndFrame.
void appRender(void);
