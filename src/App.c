#include "App.h"
#include "Image.h"
#include "Rclone.h"
#include "Ui.h"
#include "UiScript.h"
#include "Utf8.h"

#include <stdlib.h>
#include <string.h>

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
// lives in Playground.c; the script harness here is a copy of its one.

// NOTE: The window's client size under --ui-script, so rects match on any machine.
#define APP_SCRIPT_WINDOW_WIDTH 1280
#define APP_SCRIPT_WINDOW_HEIGHT 720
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

    UiScript* script; // NOTE: 0 without --ui-script.
    Str8 dumpPath;
    u32 windowWidth; // NOTE: The last update's, for shots.
    u32 windowHeight;

    RcloneListJob job;
    f32 pollWait;
    UiScroll files;
} AppState;

static AppState g_App;
static const MemoryStackMark g_FrameStart = {0}; // NOTE: The empty stack, to rewind the frame stack to.

static Str8 appConcat(MemoryStack* stack, Str8 a, Str8 b)
{
    Str8 result = {0};
    result.data = mmStackPushAligned(stack, a.size + b.size, 1);
    if (!result.data)
    {
        return result;
    }
    result.size = a.size + b.size;
    memcpy(result.data, a.data, a.size);
    memcpy(result.data + a.size, b.data, b.size);
    return result;
}

// NOTE: For a script run that can't start: the reason goes into the dump file, so an automated run sees why, and the
// app exits with 2, like for a bad script.
static void appScriptError(const char* format, Str8 value)
{
    char* message = mmStackPush(&g_App.frame, 1024);
    if (message)
    {
        // NOTE: snprintf returns the length it wanted, which a long path can push past the buffer.
        i32 messageSize = stbsp_snprintf(message, 1024, format, (int)value.size, (const char*)value.data);
        Str8 dump =
        {
            .data = (u8*)message,
            .size = messageSize < 1024 ? (uptr)messageSize : 1023,
        };
        sysWriteFile(&g_App.frame, g_App.dumpPath, dump);
    }
    mmStackRewind(&g_App.frame, g_FrameStart);
    sysQuit(2);
}

// NOTE: --ui-script <file> runs a UI test script (UiScript.h); --ui-dump <file> is where its dump goes; --ui-timeout
// <seconds> limits the run.
static void appLoadScript(Str8* args, u32 argCount)
{
    Str8 scriptPath = {0};
    Str8 timeoutArg = {0};
    g_App.dumpPath = Str8Lit("ui-dump.txt");
    for (u32 i = 0; i + 1 < argCount; i += 1)
    {
        Str8 arg = args[i];
        Str8 value = args[i + 1];
        if (arg.size == 11 && memcmp(arg.data, "--ui-script", 11) == 0)
        {
            scriptPath = value;
        }
        else if (arg.size == 9 && memcmp(arg.data, "--ui-dump", 9) == 0)
        {
            // NOTE: args die after appInit, so keep a copy.
            Str8 none = {0};
            Str8 copy = appConcat(&g_App.permanent, value, none);
            g_App.dumpPath = copy.data ? copy : g_App.dumpPath;
        }
        else if (arg.size == 12 && memcmp(arg.data, "--ui-timeout", 12) == 0)
        {
            timeoutArg = value;
        }
    }
    if (!scriptPath.size)
    {
        return;
    }

    f64 timeout = 60.0;
    if (timeoutArg.size)
    {
        char number[32] = {0};
        char* end = 0;
        if (timeoutArg.size < sizeof(number))
        {
            memcpy(number, timeoutArg.data, timeoutArg.size);
            timeout = strtod(number, &end);
        }
        if (end != number + timeoutArg.size || timeout <= 0.0)
        {
            appScriptError("error: bad --ui-timeout \"%.*s\"\nend fail\n", timeoutArg);
            return;
        }
    }
    Str8 text = {0};
    if (!sysReadFile(&g_App.permanent, scriptPath, &text))
    {
        appScriptError("error: can't read the script \"%.*s\"\nend fail\n", scriptPath);
        return;
    }
    g_App.script = uiScriptCreate(&g_App.permanent, text, timeout);
    sysSetWindowSize(APP_SCRIPT_WINDOW_WIDTH, APP_SCRIPT_WINDOW_HEIGHT);
}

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
    Str8 fontPath = appConcat(&g_App.frame, exeDirectory, Str8Lit("assets/fonts/Roboto-Medium.ttf"));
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
    appLoadScript(args, argCount);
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
        uiBeginRow(ui);
        appText(ui, appFormatSize(file->size), TextAlign_Right, APP_SIZE_WIDTH);
        appText(ui, file->path, TextAlign_Left, 0);
        uiEndRow(ui);
        uiPopId(ui);
    }
    uiEndList(ui, list);
    uiEndScroll(ui);
}

b32 appUpdate(SysInput* input, f32 dt)
{
    g_App.windowWidth = input->windowWidth;
    g_App.windowHeight = input->windowHeight;
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 scriptRunning = 0;
    if (g_App.script)
    {
        frameInput.dpiScale = 1.0f; // NOTE: Scale 1, so a script's rects and values match on any monitor.
        scriptRunning = uiScriptStep(g_App.script, g_App.ui, &frameInput, sysGetSeconds());
    }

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

    if (g_App.script)
    {
        Str8 dump = uiScriptTakeDump(g_App.script);
        if (dump.size)
        {
            sysWriteFile(&g_App.frame, g_App.dumpPath, dump);
        }
        i32 exitCode = uiScriptExitCode(g_App.script);
        if (exitCode >= 0)
        {
            sysQuit(exitCode);
        }
    }
    mmStackRewind(&g_App.frame, g_FrameStart);
    // NOTE: While the listing runs the app keeps ticking, to poll; the update that sees it finish still redraws.
    return changed || scriptRunning || listing;
}

// NOTE: Writes the back buffer, which holds the frame just submitted, to a PNG.
static b32 appWriteShot(Str8 path)
{
    MemoryStackMark mark = mmStackGetMark(&g_App.frame);
    uptr size = (uptr)g_App.windowWidth * g_App.windowHeight * sizeof(u32);
    Image shot =
    {
        .pixels = mmStackPushAligned(&g_App.frame, size, _Alignof(u32)),
        .width = g_App.windowWidth,
        .height = g_App.windowHeight,
    };
    b32 ok = shot.pixels && rReadPixels(shot.pixels, shot.width, shot.height);
    ok = ok && imgWritePng(&g_App.frame, path, &shot);
    mmStackRewind(&g_App.frame, mark);
    return ok;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    if (!g_App.script)
    {
        return;
    }
    Str32 path = uiScriptTakeShot(g_App.script);
    if (path.size)
    {
        uiScriptShotDone(g_App.script, appWriteShot(utf8FromStr32(&g_App.frame, path)));
    }
    if (uiScriptTakeDeviceLoss(g_App.script))
    {
        rLoseDevice();
    }
}
