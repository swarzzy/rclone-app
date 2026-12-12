#include "App.h"

// NOTE: The real app. An empty window for now: the platform clears the back buffer and nothing is drawn on top.
// The UI framework's test screen lives in Playground.c.

b32 appInit(Str8 exeDirectory, Str8* args, u32 argCount)
{
    (void)exeDirectory;
    (void)args;
    (void)argCount;
    return 1;
}

b32 appUpdate(SysInput* input, f32 dt)
{
    (void)input;
    (void)dt;
    return 0;
}

void appRender(void)
{
}
