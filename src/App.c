#include "App.h"
#include "Rclone.h"
#include "Ui.h"
#include "ScriptRunner.h"
#include "Strings.h"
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

// NOTE: The real app: every file of the "s3" remote in rclone.conf, with its size. The UI framework's test screen
// lives in Playground.c.

// NOTE: Seconds between job/status calls while the listing runs.
#define APP_POLL_INTERVAL 0.25f
#define APP_ROW_HEIGHT 20.0f
#define APP_SIZE_WIDTH 80.0f

typedef struct AppState
{
    // NOTE: permanent lives as long as the app, and holds the listing. frame is rewound after every update.
    MemoryStack permanent;
    MemoryStack frame;
    TextContext* text;
    TextFont* font;
    UiContext* ui;
    DrawList list;

    ScriptRunner runner;

    RcloneListJob job;
    f32 pollWait;
    UiScroll files;
} AppState;

static AppState g_App;
static const MemoryStackMark g_FrameStart = {0}; // NOTE: The empty stack, to rewind the frame stack to.

b32 appInit(Str8 exeDirectory, Str8* args, u32 argCount)
{
    // NOTE: Address space only; pages are committed as the stacks grow.
    g_App.permanent = mmStackReserve(Gigabytes(1));
    g_App.frame = mmStackReserve(Gigabytes(1));
    if (!g_App.permanent.memory || !g_App.frame.memory)
    {
        return 0;
    }
    g_App.text = txtCreate(&g_App.permanent);
    if (!g_App.text)
    {
        return 0;
    }
    // NOTE: A missing font leaves 0: the app runs, but draws no text.
    Str8 fontPath = str8Concat(&g_App.frame, exeDirectory, Str8Lit("assets/fonts/Roboto-Medium.ttf"));
    Str8 fontFile = {0};
    if (fontPath.data && sysReadFile(&g_App.permanent, fontPath, &fontFile))
    {
        g_App.font = txtAddFont(g_App.text, fontFile);
    }
    if (g_App.font)
    {
        txtPrewarm(g_App.text, g_App.font, ' ', '~');
    }
    else
    {
        LogError("can't load the font Roboto-Medium.ttf");
    }
    mmStackRewind(&g_App.frame, g_FrameStart);
    g_App.ui = uiCreate(&g_App.permanent, g_App.text, g_App.font);
    if (!g_App.ui)
    {
        return 0;
    }
    srunStart(&g_App.runner, &g_App.permanent, &g_App.frame, args, argCount);
    rcListStart(&g_App.frame, &g_App.permanent, Str8Lit("s3:"), &g_App.job);
    // NOTE: The first poll after one interval: a job that fails at once still shows "Loading..." first.
    g_App.pollWait = APP_POLL_INTERVAL;
    return 1;
}

static void appText(UiContext* ui, Str32 text, TextAlign align, f32 width)
{
    TextStyle style =
    {
        .font = g_App.font,
        .size = 14.0f,
        .color = DrawColor(225, 227, 232, 255),
        .align = align,
        .valign = TextVAlign_Center,
    };
    uiText(ui, text, &style, width, APP_ROW_HEIGHT);
}

// NOTE: A status or an error, wrapped to the window's width.
static void appMessage(UiContext* ui, Str32 text)
{
    TextStyle style =
    {
        .font = g_App.font,
        .size = 14.0f,
        .color = DrawColor(225, 227, 232, 255),
        .wrap = 1,
    };
    uiText(ui, text, &style, 0, 0);
}

// NOTE: Binary units, as Windows Explorer shows them: 1 KB is 1024 bytes.
static Str32 appFormatSize(i64 size)
{
    static const char* units[] = {"KB", "MB", "GB", "TB"};
    char text[32];
    i32 length = 0;
    if (size < 1024)
    {
        length = stbsp_snprintf(text, sizeof(text), "%lld B", (long long)size);
    }
    else
    {
        f64 value = (f64)size / 1024.0;
        u32 unit = 0;
        while (value >= 1024.0 && unit + 1 < ArrayCount(units))
        {
            value /= 1024.0;
            unit += 1;
        }
        length = stbsp_snprintf(text, sizeof(text), "%.1f %s", value, units[unit]);
    }
    // NOTE: The text is ASCII, so each byte is one character.
    Str32 result = {0};
    result.data = mmStackPushAligned(&g_App.frame, (uptr)length * sizeof(u32), _Alignof(u32));
    if (!result.data)
    {
        return result;
    }
    for (i32 i = 0; i < length; i += 1)
    {
        result.data[i] = (u8)text[i];
    }
    result.size = (uptr)length;
    return result;
}

static void appFileList(UiContext* ui)
{
    RcloneListJob* job = &g_App.job;
    if (!job->finished)
    {
        appMessage(ui, Str32Lit("Loading..."));
        return;
    }
    if (job->error.size)
    {
        appMessage(ui, job->error);
        return;
    }
    if (!job->fileCount)
    {
        appMessage(ui, Str32Lit("No files"));
        return;
    }
    uiBeginScroll(ui, Str32Lit("Files"), &g_App.files, 0, 0);
    UiList list = uiBeginList(ui, job->fileCount, APP_ROW_HEIGHT);
    for (u32 i = list.first; i < list.end; i += 1)
    {
        RcloneFile* file = &job->files[i];
        uiPushIndex(ui, i);
        if (uiBeginItem(ui, file->path, APP_ROW_HEIGHT))
        {
            Str8 path = utf8FromStr32(&g_App.frame, file->path);
            LogInfo("clicked %.*s", (int)path.size, (const char*)path.data);
        }
        appText(ui, appFormatSize(file->size), TextAlign_Right, APP_SIZE_WIDTH);
        appText(ui, file->path, TextAlign_Left, 0);
        uiEndItem(ui);
        uiPopId(ui);
    }
    uiEndList(ui, list);
    uiEndScroll(ui);
}

b32 appUpdate(SysInput* input, f32 dt)
{
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 scriptRunning = srunBeginUpdate(&g_App.runner, g_App.ui, &frameInput);

    b32 listing = !g_App.job.finished;
    if (listing)
    {
        g_App.pollWait -= dt;
        if (g_App.pollWait <= 0.0f)
        {
            g_App.pollWait = APP_POLL_INTERVAL;
            rcListPoll(&g_App.frame, &g_App.permanent, &g_App.job);
        }
    }

    uiBegin(g_App.ui, &frameInput, &g_App.list);
    appFileList(g_App.ui);
    b32 changed = uiEnd(g_App.ui);

    srunEndUpdate(&g_App.runner, &g_App.frame);
    mmStackRewind(&g_App.frame, g_FrameStart);
    // NOTE: While the listing runs the app keeps ticking, to poll; the update that sees it finish still redraws.
    return changed || scriptRunning || listing;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    srunEndRender(&g_App.runner, &g_App.frame);
}
