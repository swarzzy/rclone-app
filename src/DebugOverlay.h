#pragma once

#include "Platform.h"

b32 ovlInit(void);
b32 ovlUpdate(SysInput* input, f32 dt);
void ovlBuild(void);
void ovlRender(void);
UiContext* ovlOpenForScript(void);
// NOTE: The memory scope hooks (mmSetScopeHooks) and sysRecordAppStats, wired by the platform.
void ovlOnMark(const MemoryStack* stack, const char* subsystem, const char* name, uptr used);
void ovlOnRewind(const MemoryStack* stack, uptr used);
void ovlRecordAppStats(const MemoryStack* permanent, const MemoryStack* frame, UiContext* ui, const DrawList* list);
