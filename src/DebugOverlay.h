#pragma once

#include "Platform.h"

b32 ovlInit(Str8 exeDirectory);
b32 ovlUpdate(SysInput* input, f32 dt);
void ovlRender(void);
