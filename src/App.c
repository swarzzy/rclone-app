#include "App.h"

b32 appUpdate(f32 dt)
{
    (void)dt;
    return 0;
}

void appRender(DrawList* list, u32 width, u32 height)
{
    // NOTE: Test triangle, centered and scaled with the window.
    Vector2 center = v2Scale(MakeVector2u(width, height), 0.5f);
    f32 r = 0.4f * fMin((f32)width, (f32)height);
    DrawVertex vertices[3] =
    {
        {v2Add(center, MakeVector2(0.0f, -r)), DrawColor(230, 60, 60, 255)},
        {v2Add(center, MakeVector2(0.866f * r, 0.5f * r)), DrawColor(60, 200, 90, 255)},
        {v2Add(center, MakeVector2(-0.866f * r, 0.5f * r)), DrawColor(60, 110, 230, 255)},
    };
    u32 indices[3] = {0, 1, 2};
    rListPush(list, vertices, 3, indices, 3);
}
