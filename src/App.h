#pragma once

#include "Base.h"
#include "Memory.h"
#include "Platform.h"
#include "Renderer.h"

typedef struct UiContext UiContext;

// NOTE: Startup records at most ten permanent scopes and an update uses fewer frame scopes.
#define APP_MEMORY_SCOPE_CAPACITY 16

// NOTE: For the debug overlay (DebugOverlay.c): the app's own memory, UI and draw list after its last update.
typedef struct AppStats
{
    const MemoryStack* permanent;
    const MemoryStack* frame; // NOTE: Snapshot from before the last update rewound.
    UiContext* ui;
    const DrawList* list;
} AppStats;

AppStats appGetStats(void);

// NOTE: Called once before the first update. exeDirectory ends with a separator; args are the command line
// without the exe name. All UTF-8, valid only during the call. Returns 0 when the app can't start.
b32 appInit(Str8 exeDirectory, Str8* args, u32 argCount);
// NOTE: Runs at a fixed step. Returns nonzero while the app needs ticks and redraws (an animation, a running job).
b32 appUpdate(SysInput* input, f32 dt);
// NOTE: Submits the draw list the last update built. Call between rBeginFrame and rEndFrame.
void appRender(void);
