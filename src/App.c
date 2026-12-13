#include "App.h"
#include "FileCache.h"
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
    // NOTE: permanent lives as long as the app. frame is rewound after every update. listing holds the job's reply until
    // the next job starts.
    MemoryStack permanent;
    MemoryStack frame;
    MemoryStack listing;
    TextContext* text;
    TextFont* font;
    UiContext* ui;
    DrawList list;

    ScriptRunner runner;

    FileCache cache;
    RcloneListJob job; // NOTE: Lists the cache's open path.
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
    g_App.listing = mmStackReserve(Gigabytes(1));
    if (!g_App.permanent.memory || !g_App.frame.memory || !g_App.listing.memory || !fcCreate(&g_App.cache))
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
    rcListStart(&g_App.frame, &g_App.listing, Str8Lit("s3:"), g_App.cache.openPath, &g_App.job);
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

// NOTE: The open path, "/", name; just name at the root. On the frame stack.
static Str32 appBuildFilePath(Str32 name)
{
    Str32 openPath = g_App.cache.openPath;
    if (!openPath.size)
    {
        return name;
    }
    return appJoinText(&g_App.frame, appJoinText(&g_App.frame, openPath, Str32Lit("/")), name);
}

// NOTE: Name and Size headers: a click sorts by that column, a second click flips it.
static void appDrawSortHeaders(UiContext* ui)
{
    FileCache* cache = &g_App.cache;
    uiBeginRow(ui);
    if (uiButton(ui, Str32Lit("Size"), APP_SIZE_WIDTH))
    {
        fcSort(cache, cache->sort == RcloneSort_SizeAscending ? RcloneSort_SizeDescending : RcloneSort_SizeAscending);
    }
    if (uiButton(ui, Str32Lit("Name"), 0))
    {
        fcSort(cache, cache->sort == RcloneSort_NameAscending ? RcloneSort_NameDescending : RcloneSort_NameAscending);
    }
    uiEndRow(ui);
}

// NOTE: Shows the open directory's rows from the cache at once, while the job refreshes them.
static b32 appFileList(UiContext* ui, Str32* target)
{
    FileCache* cache = &g_App.cache;
    appMessage(ui, appJoinText(&g_App.frame, Str32Lit("s3:"), cache->openPath));
    RcloneListJob* job = &g_App.job;
    if (!job->finished)
    {
        appMessage(ui, Str32Lit("Loading..."));
    }
    else if (job->error.size)
    {
        appMessage(ui, job->error);
    }
    else if (cache->openCached && !cache->fileCount)
    {
        appMessage(ui, Str32Lit("No files"));
    }

    if (cache->fileCount)
    {
        appDrawSortHeaders(ui);
    }
    u32 hasParent = cache->openPath.size != 0;
    u32 rowCount = hasParent + cache->fileCount;
    if (!rowCount)
    {
        return 0;
    }
    b32 navigate = 0;
    uiBeginScroll(ui, Str32Lit("Files"), &g_App.files, 0, 0);
    UiList list = uiBeginList(ui, rowCount, APP_ROW_HEIGHT);
    for (u32 i = list.first; i < list.end; i += 1)
    {
        RcloneFile* file = i < hasParent ? 0 : &cache->files[i - hasParent];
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
                Str32 parent = cache->openPath;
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
                *target = appBuildFilePath(file->name);
                navigate = 1;
            }
            else
            {
                LogInfo("clicked %s", utf8Text(appBuildFilePath(file->name)).data);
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
    return navigate;
}

b32 appUpdate(SysInput* input, f32 dt)
{
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 scriptRunning = srunBeginUpdate(&g_App.runner, g_App.ui, &frameInput);

    RcloneListJob* job = &g_App.job;
    b32 listing = !job->finished;
    if (listing)
    {
        g_App.pollWait -= dt;
        if (g_App.pollWait <= 0.0f)
        {
            g_App.pollWait = APP_POLL_INTERVAL;
            rcListPoll(&g_App.frame, &g_App.listing, job);
            if (job->finished && !job->error.size)
            {
                fcStore(&g_App.cache, g_App.cache.openPath, job->files, job->fileCount);
            }
        }
    }

    uiBegin(g_App.ui, &frameInput, &g_App.list);
    Str32 target = {0};
    b32 navigate = appFileList(g_App.ui, &target);
    b32 changed = uiEnd(g_App.ui);

    if (navigate)
    {
        // NOTE: A reply of the stopped job is never polled, so it can't land in the new directory. target can point into
        // the open path or the cache, which fcOpen changes: copy it first.
        if (!job->finished)
        {
            rcJobStop(&g_App.frame, job->id);
        }
        Str32 none = {0};
        fcOpen(&g_App.cache, appJoinText(&g_App.frame, target, none));
        MemoryStackMark listingStart = {0};
        mmStackRewind(&g_App.listing, listingStart);
        rcListStart(&g_App.frame, &g_App.listing, Str8Lit("s3:"), g_App.cache.openPath, &g_App.job);
        g_App.pollWait = APP_POLL_INTERVAL;
        UiScroll scroll = {0};
        g_App.files = scroll;
    }

    srunEndUpdate(&g_App.runner, &g_App.frame);
    mmStackRewind(&g_App.frame, g_FrameStart);
    // NOTE: While the listing runs the app keeps ticking, to poll; the update that sees it finish still redraws.
    return changed || scriptRunning || listing || navigate;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    srunEndRender(&g_App.runner, &g_App.frame);
}
