#include "App.h"

typedef struct AppState
{
    b32 dragging;
    Vector2 lastMouse;
    Vector2 offset; // NOTE: Test triangle offset from the window center, moved by dragging it with the left button.
} AppState;

static AppState g_App;

b32 appUpdate(PlatformInput* input, f32 dt)
{
    (void)dt;
    if (input->mouseButtons[MouseButton_Left].pressCount > 0)
    {
        g_App.dragging = 1;
    }
    if (g_App.dragging)
    {
        g_App.offset = v2Add(g_App.offset, v2Sub(input->mouse, g_App.lastMouse));
    }
    if (!input->mouseButtons[MouseButton_Left].down)
    {
        g_App.dragging = 0;
    }
    if (input->keys[Key_Escape].pressCount > 0)
    {
        g_App.offset = MakeVector2(0.0f, 0.0f);
    }
    g_App.lastMouse = input->mouse;
    return 0;
}

void appRender(DrawList* list, u32 width, u32 height)
{
    // NOTE: Test triangle, centered and scaled with the window.
    Vector2 center = v2Add(v2Scale(MakeVector2u(width, height), 0.5f), g_App.offset);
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
