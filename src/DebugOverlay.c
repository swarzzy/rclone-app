#include "DebugOverlay.h"
#include "App.h"
#include "Strings.h"
#include "UiInternal.h"
#include "Utf8.h"

#include <stdio.h>

typedef struct OverlayState
{
    MemoryStack permanent;
    MemoryStack frame;
    UiContext* ui;
    TextFont* font;
    DrawList* list;
    SysInput layoutInput;
    b32 shown;
    b32 toggleKeyDown;
    f64 sampleStart;
    u32 frames;
    f64 fps;
    f64 lastRender;
} OverlayState;

static OverlayState g_Overlay;

b32 ovlInit(Str8 exeDirectory)
{
    g_Overlay.permanent = mmStackReserve(Megabytes(32));
    g_Overlay.frame = mmStackReserve(Megabytes(1));
    g_Overlay.list = mmStackPush(&g_Overlay.permanent, sizeof(DrawList));
    Str8 path = str8Concat(&g_Overlay.frame, exeDirectory, Str8Lit("assets/fonts/Roboto-Medium.ttf"));
    Str8 file = {0};
    // NOTE: A failed init keeps its stacks: it runs once, and they are only reserved address space.
    if (!g_Overlay.list || !path.data || !sysReadFile(&g_Overlay.permanent, path, &file))
    {
        return 0;
    }

    MemoryStackMark start = {0};
    mmStackRewind(&g_Overlay.frame, start);
    TextContext* text = txtCreate(&g_Overlay.permanent);
    g_Overlay.font = text ? txtAddFont(text, file) : 0;
    g_Overlay.ui = g_Overlay.font ? uiCreate(&g_Overlay.permanent, text, g_Overlay.font) : 0;
    return g_Overlay.ui != 0;
}

b32 ovlUpdate(SysInput* input, f32 dt)
{
    (void)dt;
    if (!g_Overlay.ui)
    {
        return 0;
    }

    // NOTE: Count physical presses from releases and the change in down state, ignoring auto-repeat.
    ButtonState key = input->keys[Key_F1];
    u32 presses = key.releaseCount + (u32)(key.down != 0) - (u32)(g_Overlay.toggleKeyDown != 0);
    g_Overlay.toggleKeyDown = key.down;
    if (presses % 2)
    {
        g_Overlay.shown = !g_Overlay.shown;
        g_Overlay.sampleStart = sysGetSeconds();
        g_Overlay.frames = 0;
        g_Overlay.fps = 0.0;
    }

    g_Overlay.layoutInput.windowWidth = input->windowWidth;
    g_Overlay.layoutInput.windowHeight = input->windowHeight;
    g_Overlay.layoutInput.dpiScale = input->dpiScale;
    return g_Overlay.shown;
}

static void ovlFormatSize(char* buffer, uptr capacity, uptr size)
{
    if (size >= Megabytes(1))
    {
        snprintf(buffer, capacity, "%.1f MB", (f64)size / Megabytes(1));
    }
    else if (size >= Kilobytes(1))
    {
        snprintf(buffer, capacity, "%.1f KB", (f64)size / Kilobytes(1));
    }
    else
    {
        snprintf(buffer, capacity, "%zu B", size);
    }
}

void ovlRender(void)
{
    if (!g_Overlay.shown)
    {
        return;
    }

    // NOTE: A gap with no frames (minimized, idle) starts a new sample, so it doesn't read as a slow frame.
    f64 now = sysGetSeconds();
    if (now - g_Overlay.lastRender > 0.25)
    {
        g_Overlay.sampleStart = now;
        g_Overlay.frames = 0;
    }
    g_Overlay.lastRender = now;
    g_Overlay.frames += 1;
    f64 elapsed = now - g_Overlay.sampleStart;
    if (elapsed >= 0.5)
    {
        g_Overlay.fps = g_Overlay.frames / elapsed;
        g_Overlay.sampleStart = now;
        g_Overlay.frames = 0;
    }
    f64 frameMs = g_Overlay.fps > 0.0 ? 1000.0 / g_Overlay.fps : 0.0;

    // NOTE: The app has already updated, including on frames with multiple update ticks.
    AppStats stats = appGetStats();
    u32 widgets = stats.ui->last ? stats.ui->last->count : 0;
    char permanentUsed[32];
    char permanentCommitted[32];
    char frameUsed[32];
    ovlFormatSize(permanentUsed, sizeof(permanentUsed), stats.permanent->used);
    ovlFormatSize(permanentCommitted, sizeof(permanentCommitted), stats.permanent->committed);
    ovlFormatSize(frameUsed, sizeof(frameUsed), stats.frameUsed);
    char label[256];
    i32 length = snprintf(label, sizeof(label),
        "fps %.0f   frame %.1f ms\npermanent %s / %s\nframe %s\nwidgets %u\n"
        "vertices %u   triangles %u   draw calls %u",
        g_Overlay.fps, frameMs, permanentUsed, permanentCommitted, frameUsed, widgets,
        stats.list->vertexCount, stats.list->indexCount / 3, stats.list->commandCount);
    Str8 utf8 =
    {
        .data = (u8*)label,
        .size = (uptr)length,
    };

    UiContext* ui = g_Overlay.ui;
    DrawList* list = g_Overlay.list;
    uiBegin(ui, &g_Overlay.layoutInput, list);
    f32 right = 340.0f * ui->scale;
    f32 bottom = 116.0f * ui->scale;
    u32 color = DrawColor(12, 14, 18, 224);
    DrawVertex background[] =
    {
        {.position = {.x = 0.0f, .y = 0.0f}, .color = color},
        {.position = {.x = right, .y = 0.0f}, .color = color},
        {.position = {.x = right, .y = bottom}, .color = color},
        {.position = {.x = 0.0f, .y = bottom}, .color = color},
    };
    const u32 indices[] = {0, 1, 2, 0, 2, 3};
    rListSetState(list, ui->clips[0], RENDER_WHITE_TEXTURE, DrawShader_Textured);
    rListPush(list, background, ArrayCount(background), indices, ArrayCount(indices));

    TextStyle style =
    {
        .font = g_Overlay.font,
        .size = 13.0f,
        .color = DrawColor(240, 242, 245, 255),
    };
    uiText(ui, utf8ToStr32(&g_Overlay.frame, utf8), &style, 316.0f, 0.0f);
    uiEnd(ui);
    MemoryStackMark start = {0};
    mmStackRewind(&g_Overlay.frame, start);
    rSubmit(list);
}
