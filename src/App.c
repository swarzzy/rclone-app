#include "App.h"

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#endif
#include <stb/stb_sprintf.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

typedef struct AppState
{
    b32 dragging;
    Vector2 lastMouse;
    Vector2 offset; // NOTE: Test triangle offset from the window center, moved by dragging it with the left button.
} AppState;

static AppState g_App;

static const char* appKeyName(Key key, char* buffer, u32 bufferSize)
{
    static const char* names[Key_A] =
    {
        [Key_None] = "None",
        [Key_Tab] = "Tab",
        [Key_Left] = "Left",
        [Key_Right] = "Right",
        [Key_Up] = "Up",
        [Key_Down] = "Down",
        [Key_PageUp] = "PageUp",
        [Key_PageDown] = "PageDown",
        [Key_Home] = "Home",
        [Key_End] = "End",
        [Key_Insert] = "Insert",
        [Key_Delete] = "Delete",
        [Key_Backspace] = "Backspace",
        [Key_Space] = "Space",
        [Key_Enter] = "Enter",
        [Key_Escape] = "Escape",
        [Key_Shift] = "Shift",
        [Key_Ctrl] = "Ctrl",
        [Key_Alt] = "Alt",
    };
    if (key < Key_A)
    {
        return names[key];
    }
    if (key <= Key_Z)
    {
        stbsp_snprintf(buffer, (int)bufferSize, "%c", 'A' + (key - Key_A));
    }
    else
    {
        stbsp_snprintf(buffer, (int)bufferSize, "F%d", 1 + (key - Key_F1));
    }
    return buffer;
}

// NOTE: Test aid: every input event the app sees goes to the log (debug builds only).
static void appLogInput(SysInput* input)
{
    char nameBuffer[8];
    for (u32 i = 0; i < Key_Count; i += 1)
    {
        ButtonState* key = &input->keys[i];
        if (key->pressCount || key->releaseCount)
        {
            const char* name = appKeyName((Key)i, nameBuffer, sizeof(nameBuffer));
            LogDebug("key %s: down %d, pressed %u, released %u", name, key->down, key->pressCount, key->releaseCount);
        }
    }
    static const char* buttonNames[MouseButton_Count] = {"left", "right", "middle"};
    for (u32 i = 0; i < MouseButton_Count; i += 1)
    {
        ButtonState* button = &input->mouseButtons[i];
        if (button->pressCount || button->releaseCount)
        {
            LogDebug("mouse %s: down %d, pressed %u, released %u at %.0f, %.0f", buttonNames[i], button->down,
                     button->pressCount, button->releaseCount, input->mouse.x, input->mouse.y);
        }
    }
    if (input->wheel != 0.0f || input->wheelX != 0.0f)
    {
        LogDebug("wheel %.2f, %.2f", input->wheel, input->wheelX);
    }
    if (input->textSize > 0)
    {
        LogDebug("text \"%.*s\"", (int)input->textSize, (const char*)input->text);
    }
}

b32 appUpdate(SysInput* input, f32 dt)
{
    (void)dt;
    appLogInput(input);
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
