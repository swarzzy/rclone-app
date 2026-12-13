#include "DebugOverlay.h"
#include "App.h"
#include "ProggyFont.h"
#include "UiInternal.h"
#include "Utf8.h"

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

// NOTE: The panel behind the stats, 96-DPI units: wide enough for the longest line, high enough for five lines of
// OVL_TEXT_SIZE text and the UI's padding around them.
#define OVL_PANEL_WIDTH 368.0f
#define OVL_PANEL_HEIGHT 116.0f
// NOTE: ProggyForever's 440-unit advance at 1000 units/em lands near 7 pixels at 96 DPI.
#define OVL_TEXT_SIZE 16.0f

typedef struct OverlayState
{
    MemoryStack permanent;
    MemoryStack frame;
    UiContext* ui;
    TextFont* font;
    DrawList* list;
    SysInput layoutInput;
    b32 shown;
    f64 sampleStart;
    u32 frames;
    f64 fps;
    f64 lastRender;
} OverlayState;

static OverlayState g_Overlay;

b32 ovlInit(void)
{
    g_Overlay.permanent = mmStackReserve(Megabytes(32));
    g_Overlay.frame = mmStackReserve(Megabytes(1));
    g_Overlay.list = mmStackPush(&g_Overlay.permanent, sizeof(DrawList));
    // NOTE: A failed init keeps its stacks: it runs once, and they are only reserved address space.
    if (!g_Overlay.list)
    {
        return 0;
    }

    TextContext* text = txtCreate(&g_Overlay.permanent);
    // NOTE: txtAddFont retains the bytes, and Str8's data pointer is mutable.
    Str8 fontBytes = {.data = (u8*)g_ProggyFont, .size = sizeof(g_ProggyFont)};
    g_Overlay.font = text ? txtAddFont(text, fontBytes) : 0;
    if (!g_Overlay.font)
    {
        return 0;
    }

    txtPrewarm(text, g_Overlay.font, ' ', '~');
    g_Overlay.ui = uiCreate(&g_Overlay.permanent, text, g_Overlay.font);
    return g_Overlay.ui != 0;
}

b32 ovlUpdate(SysInput* input, f32 dt)
{
    (void)dt;
    if (!g_Overlay.ui)
    {
        return 0;
    }

    if (sysGetKeyPressed(input, Key_F1))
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

static void ovlFormatSize(char* buffer, i32 capacity, uptr size)
{
    if (size >= Megabytes(1))
    {
        stbsp_snprintf(buffer, capacity, "%.1f MB", (f64)size / Megabytes(1));
    }
    else if (size >= Kilobytes(1))
    {
        stbsp_snprintf(buffer, capacity, "%.1f KB", (f64)size / Kilobytes(1));
    }
    else
    {
        stbsp_snprintf(buffer, capacity, "%llu B", (unsigned long long)size);
    }
}

// NOTE: The overlay's lines for the app's stats, on stack.
static Str32 ovlStatsText(MemoryStack* stack, AppStats stats, f64 fps)
{
    f64 frameMs = fps > 0.0 ? 1000.0 / fps : 0.0;
    u32 widgets = stats.ui && stats.ui->last ? stats.ui->last->count : 0;
    char permanentUsed[32];
    char permanentCommitted[32];
    char frameUsed[32];
    ovlFormatSize(permanentUsed, sizeof(permanentUsed), stats.permanent->used);
    ovlFormatSize(permanentCommitted, sizeof(permanentCommitted), stats.permanent->committed);
    ovlFormatSize(frameUsed, sizeof(frameUsed), stats.frameUsedBeforeRewind);
    char text[256];
    i32 length = stbsp_snprintf(text, sizeof(text),
        "fps %.0f   frame %.1f ms\npermanent %s / %s\nframe %s\nwidgets %u\n"
        "vertices %u   triangles %u   draw calls %u",
        fps, frameMs, permanentUsed, permanentCommitted, frameUsed, widgets,
        stats.list->vertexCount, stats.list->indexCount / 3, stats.list->commandCount);
    Str8 utf8 = {.data = (u8*)text, .size = (uptr)length};
    return utf8ToStr32(stack, utf8);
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

    MemoryStackMark frameStart = mmStackGetMark(&g_Overlay.frame);
    UiContext* ui = g_Overlay.ui;
    DrawList* list = g_Overlay.list;
    uiBegin(ui, &g_Overlay.layoutInput, list);
    f32 right = OVL_PANEL_WIDTH * ui->scale;
    f32 bottom = OVL_PANEL_HEIGHT * ui->scale;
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
        .size = OVL_TEXT_SIZE,
        .color = DrawColor(240, 242, 245, 255),
    };
    // NOTE: The app has already updated, including on frames with multiple update ticks.
    uiText(ui, ovlStatsText(&g_Overlay.frame, appGetStats(), g_Overlay.fps), &style, 0.0f, 0.0f);
    uiEnd(ui);
    mmStackRewind(&g_Overlay.frame, frameStart);
    rSubmit(list);
}
