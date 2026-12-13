#include "App.h"
#include "Rclone.h"
#include "Ui.h"
#include "ScriptRunner.h"
#include "Strings.h"
#include "Utf8.h"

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

// NOTE: The real app browses the "s3" remote in rclone.conf. The UI framework's test screen lives in Playground.c.

// NOTE: Seconds between job/status calls while the listing runs.
#define APP_POLL_INTERVAL 0.25f
#define APP_ROW_HEIGHT 20.0f
#define APP_SIZE_WIDTH 80.0f

typedef struct AppState
{
    // NOTE: permanent lives as long as the app, and holds the listing. frame is rewound after every update.
    MemoryStack permanent;
    MemoryStack frame;
    MemoryStackMark frameStart;
    MemoryStack frameSnapshot;
    MemoryScope permanentScopes[APP_MEMORY_SCOPE_CAPACITY];
    MemoryScope frameScopes[APP_MEMORY_SCOPE_CAPACITY];
    MemoryScope frameSnapshotScopes[APP_MEMORY_SCOPE_CAPACITY];
    TextContext* text;
    TextFont* font;
    UiContext* ui;
    DrawList list;

    ScriptRunner runner;

    MemoryStackMark listingStart;
    Str32 path;
    RcloneListJob job;
    f32 pollWait;
    UiScroll files;
} AppState;

static AppState g_App;

b32 appInit(Str8 exeDirectory, Str8* args, u32 argCount)
{
    // NOTE: Address space only; pages are committed as the stacks grow.
    g_App.permanent = mmStackReserve(Gigabytes(1));
    g_App.frame = mmStackReserve(Gigabytes(1));
    if (!g_App.permanent.memory || !g_App.frame.memory)
    {
        return 0;
    }
    g_App.permanent.scopes = g_App.permanentScopes;
    g_App.permanent.scopeCapacity = ArrayCount(g_App.permanentScopes);
    g_App.frame.scopes = g_App.frameScopes;
    g_App.frame.scopeCapacity = ArrayCount(g_App.frameScopes);
    g_App.frameStart = mmStackGetMark(&g_App.frame);

    mmStackBeginScope(&g_App.permanent, "text");
    g_App.text = txtCreate(&g_App.permanent);
    mmStackEndScope(&g_App.permanent);
    if (!g_App.text)
    {
        return 0;
    }
    // NOTE: A missing font leaves 0: the app runs, but draws no text.
    Str8 fontPath = str8Concat(&g_App.frame, exeDirectory, Str8Lit("assets/fonts/Roboto-Medium.ttf"));
    Str8 fontFile = {0};
    mmStackBeginScope(&g_App.permanent, "font file");
    b32 loaded = fontPath.data && sysReadFile(&g_App.permanent, fontPath, &fontFile);
    mmStackEndScope(&g_App.permanent);
    if (loaded)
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
    mmStackRewind(&g_App.frame, g_App.frameStart);
    mmStackBeginScope(&g_App.permanent, "ui");
    g_App.ui = uiCreate(&g_App.permanent, g_App.text, g_App.font);
    mmStackEndScope(&g_App.permanent);
    if (!g_App.ui)
    {
        return 0;
    }
    mmStackBeginScope(&g_App.permanent, "script runner");
    srunStart(&g_App.runner, &g_App.permanent, &g_App.frame, args, argCount);
    mmStackEndScope(&g_App.permanent);
    g_App.listingStart = mmStackGetMark(&g_App.permanent);
    mmStackBeginScope(&g_App.permanent, "rclone files");
    rcListStart(&g_App.frame, &g_App.permanent, Str8Lit("s3:"), g_App.path, &g_App.job);
    mmStackEndScope(&g_App.permanent);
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

static Str32 appJoinText(MemoryStack* stack, Str32 first, Str32 last)
{
    Str32 text = {0};
    uptr size = first.size + last.size;
    if (size)
    {
        text.data = mmStackPushAligned(stack, size * sizeof(u32), _Alignof(u32));
        if (text.data)
        {
            if (first.size)
            {
                memcpy(text.data, first.data, first.size * sizeof(u32));
            }
            if (last.size)
            {
                memcpy(text.data + first.size, last.data, last.size * sizeof(u32));
            }
            text.size = size;
        }
    }
    return text;
}

static b32 appFileList(UiContext* ui, Str32* target)
{
    appMessage(ui, appJoinText(&g_App.frame, Str32Lit("s3:"), g_App.path));
    RcloneListJob* job = &g_App.job;
    if (!job->finished)
    {
        appMessage(ui, Str32Lit("Loading..."));
        return 0;
    }
    if (job->error.size)
    {
        appMessage(ui, job->error);
    }
    else if (!job->fileCount)
    {
        appMessage(ui, Str32Lit("No files"));
    }

    u32 hasParent = g_App.path.size != 0;
    u32 rowCount = job->fileCount + hasParent;
    if (!rowCount)
    {
        return 0;
    }
    b32 navigate = 0;
    mmStackBeginScope(&g_App.frame, "rows");
    uiBeginScroll(ui, Str32Lit("Files"), &g_App.files, 0, 0);
    UiList list = uiBeginList(ui, rowCount, APP_ROW_HEIGHT);
    for (u32 i = list.first; i < list.end; i += 1)
    {
        RcloneFile* file = i < hasParent ? 0 : &job->files[i - hasParent];
        Str32 label = Str32Lit("..");
        if (file)
        {
            label = file->name;
            if (file->isDir)
            {
                label = appJoinText(&g_App.frame, label, Str32Lit("/"));
            }
        }
        uiPushIndex(ui, i);
        if (uiBeginItem(ui, label, APP_ROW_HEIGHT))
        {
            if (!file)
            {
                Str32 parent = g_App.path;
                while (parent.size && parent.data[parent.size - 1] != '/')
                {
                    parent.size -= 1;
                }
                if (parent.size)
                {
                    parent.size -= 1;
                }
                *target = parent;
                navigate = 1;
            }
            else if (file->isDir)
            {
                *target = file->path;
                navigate = 1;
            }
            else
            {
                LogInfo("clicked %s", utf8Text(file->path).data);
            }
        }
        if (file && !file->isDir)
        {
            appText(ui, appFormatSize(file->size), TextAlign_Right, APP_SIZE_WIDTH);
        }
        appText(ui, label, TextAlign_Left, 0);
        uiEndItem(ui);
        uiPopId(ui);
    }
    uiEndList(ui, list);
    uiEndScroll(ui);
    mmStackEndScope(&g_App.frame);
    return navigate;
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
            mmStackBeginScope(&g_App.permanent, "rclone files");
            rcListPoll(&g_App.frame, &g_App.permanent, &g_App.job);
            mmStackEndScope(&g_App.permanent);
        }
    }

    uiBegin(g_App.ui, &frameInput, &g_App.list);
    Str32 target = {0};
    mmStackBeginScope(&g_App.frame, "listing UI");
    b32 navigate = appFileList(g_App.ui, &target);
    mmStackEndScope(&g_App.frame);
    b32 changed = uiEnd(g_App.ui);

    if (navigate)
    {
        // NOTE: target points into permanent, which the rewind frees: copy it to frame first.
        Str32 none = {0};
        mmStackBeginScope(&g_App.frame, "navigation");
        target = appJoinText(&g_App.frame, target, none);
        mmStackEndScope(&g_App.frame);
        mmStackRewind(&g_App.permanent, g_App.listingStart);
        mmStackBeginScope(&g_App.permanent, "listing path");
        g_App.path = appJoinText(&g_App.permanent, target, none);
        mmStackEndScope(&g_App.permanent);
        mmStackBeginScope(&g_App.permanent, "rclone files");
        rcListStart(&g_App.frame, &g_App.permanent, Str8Lit("s3:"), g_App.path, &g_App.job);
        mmStackEndScope(&g_App.permanent);
        g_App.pollWait = APP_POLL_INTERVAL;
        UiScroll scroll = {0};
        g_App.files = scroll;
    }

    mmStackBeginScope(&g_App.frame, "script update");
    srunEndUpdate(&g_App.runner, &g_App.frame);
    mmStackEndScope(&g_App.frame);

    g_App.frameSnapshot = g_App.frame;
    g_App.frameSnapshot.scopes = g_App.frameSnapshotScopes;
    memcpy(g_App.frameSnapshotScopes, g_App.frameScopes, g_App.frame.scopeCount * sizeof(MemoryScope));
    g_App.frame.scopesDropped = 0;
    mmStackRewind(&g_App.frame, g_App.frameStart);
    // NOTE: While the listing runs the app keeps ticking, to poll; the update that sees it finish still redraws.
    return changed || scriptRunning || listing || navigate;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    srunEndRender(&g_App.runner, &g_App.frame);
}

AppStats appGetStats(void)
{
    AppStats stats =
    {
        .permanent = &g_App.permanent,
        .frame = &g_App.frameSnapshot,
        .ui = g_App.ui,
        .list = &g_App.list,
    };
    return stats;
}
