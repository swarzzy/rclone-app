#include "App.h"

b32 appUpdate(f32 dt)
{
    (void)dt;
    return 0;
}

void appRender(DrawList* list, u32 width, u32 height)
{
    // NOTE: Test triangle, centered and scaled with the window.
    f32 cx = 0.5f * (f32)width;
    f32 cy = 0.5f * (f32)height;
    f32 r = 0.4f * (f32)(width < height ? width : height);
    DrawVertex vertices[3] =
    {
        {cx, cy - r, DrawColor(230, 60, 60, 255)},
        {cx + 0.866f * r, cy + 0.5f * r, DrawColor(60, 200, 90, 255)},
        {cx - 0.866f * r, cy + 0.5f * r, DrawColor(60, 110, 230, 255)},
    };
    u32 indices[3] = {0, 1, 2};
    rListPush(list, vertices, 3, indices, 3);
}
