#pragma once

#include "Platform.h"

b32 ovlInit(void);
b32 ovlUpdate(SysInput* input, f32 deltaSeconds);
void ovlBuild(void);
void ovlRender(void);
// NOTE: Shows the overlay and returns the UI that receives script input and dumps.
UiContext* ovlOpenForUiScript(void);
// NOTE: The memory scope hooks (g_MemoryScopeHooks) and sysRecordAppStats, wired by the platform.
void ovlTrackMemoryStackMark(const MemoryStack* stack, const char* subsystem, const char* scopeName, uptr stackOffset);
void ovlTrackMemoryStackRewind(const MemoryStack* stack, uptr stackOffset);
void ovlRecordAppStats(const MemoryStack* permanent, const MemoryStack* frame, const MemoryStack* transferStack, UiContext* ui,
    const DrawList* list);
