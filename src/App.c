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
// NOTE: The most rows a directory shows, after sorting; a last row says how many more there are.
#define APP_MAX_ROWS 10000

// NOTE: One listed directory in the index, as the last finished listing of it left it, sorted by sort.
typedef struct AppDir
{
    struct AppDir* next;
    Str32 path;
    RcloneFile* files;
    u32 fileCount;
    RcloneSort sort;
} AppDir;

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

    // NOTE: The index: every directory listed so far, in RAM. It only grows: a refresh leaves the old listing on
    // permanent (#64 asks for no limits yet).
    AppDir* dirs;
    Str32 path;
    RcloneListJob job; // NOTE: Lists path.
    RcloneSort sort;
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
    rcListStart(&g_App.frame, &g_App.permanent, Str8Lit("s3:"), g_App.path, &g_App.job);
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

// NOTE: ASCII text from stbsp_snprintf, on the frame stack: each byte is one character.
static Str32 appAsciiText(const char* text, i32 length)
{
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
    return appAsciiText(text, length);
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

static AppDir* appFindDir(Str32 path)
{
    for (AppDir* dir = g_App.dirs; dir; dir = dir->next)
    {
        if (str32Equals(dir->path, path))
        {
            return dir;
        }
    }
    return 0;
}

// NOTE: Puts a finished listing of path in the index, replacing the one there.
static void appIndexListing(Str32 path, RcloneFile* files, u32 fileCount)
{
    AppDir* dir = appFindDir(path);
    if (!dir)
    {
        dir = mmStackPushAligned(&g_App.permanent, sizeof(AppDir), _Alignof(AppDir));
        if (!dir)
        {
            return;
        }
        AppDir none = {0};
        *dir = none;
        dir->path = path;
        dir->next = g_App.dirs;
        g_App.dirs = dir;
    }
    dir->files = files;
    dir->fileCount = fileCount;
    rcSortFiles(files, fileCount, g_App.sort);
    dir->sort = g_App.sort;
}

// NOTE: Name and Size headers: a click sorts by that column, a second click flips it.
static void appSortHeaders(UiContext* ui)
{
    uiBeginRow(ui);
    if (uiButton(ui, Str32Lit("Size"), APP_SIZE_WIDTH))
    {
        g_App.sort = g_App.sort == RcloneSort_SizeAscending ? RcloneSort_SizeDescending : RcloneSort_SizeAscending;
    }
    if (uiButton(ui, Str32Lit("Name"), 0))
    {
        g_App.sort = g_App.sort == RcloneSort_NameAscending ? RcloneSort_NameDescending : RcloneSort_NameAscending;
    }
    uiEndRow(ui);
}

// NOTE: Shows path's rows from the index at once, while the job refreshes them.
static b32 appFileList(UiContext* ui, Str32* target)
{
    appMessage(ui, appJoinText(&g_App.frame, Str32Lit("s3:"), g_App.path));
    RcloneListJob* job = &g_App.job;
    AppDir* dir = appFindDir(g_App.path);
    if (!job->finished)
    {
        appMessage(ui, Str32Lit("Loading..."));
    }
    else if (job->error.size)
    {
        appMessage(ui, job->error);
    }
    else if (dir && !dir->fileCount)
    {
        appMessage(ui, Str32Lit("No files"));
    }

    u32 fileCount = dir ? dir->fileCount : 0;
    if (fileCount)
    {
        appSortHeaders(ui);
        if (dir->sort != g_App.sort)
        {
            rcSortFiles(dir->files, dir->fileCount, g_App.sort);
            dir->sort = g_App.sort;
        }
    }
    u32 hasParent = g_App.path.size != 0;
    u32 shownCount = fileCount < APP_MAX_ROWS ? fileCount : APP_MAX_ROWS;
    u32 moreCount = fileCount - shownCount;
    u32 rowCount = hasParent + shownCount + (moreCount ? 1 : 0);
    if (!rowCount)
    {
        return 0;
    }
    b32 navigate = 0;
    uiBeginScroll(ui, Str32Lit("Files"), &g_App.files, 0, 0);
    UiList list = uiBeginList(ui, rowCount, APP_ROW_HEIGHT);
    for (u32 i = list.first; i < list.end; i += 1)
    {
        if (i == hasParent + shownCount)
        {
            char text[32];
            i32 length = stbsp_snprintf(text, sizeof(text), "... %u more", moreCount);
            appText(ui, appAsciiText(text, length), TextAlign_Left, 0);
            continue;
        }
        RcloneFile* file = i < hasParent ? 0 : &dir->files[i - hasParent];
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
            rcListPoll(&g_App.frame, &g_App.permanent, job);
            if (job->finished && !job->error.size)
            {
                appIndexListing(g_App.path, job->files, job->fileCount);
            }
        }
    }

    uiBegin(g_App.ui, &frameInput, &g_App.list);
    Str32 target = {0};
    b32 navigate = appFileList(g_App.ui, &target);
    b32 changed = uiEnd(g_App.ui);

    if (navigate)
    {
        // NOTE: target points into the index or the path, which permanent keeps. A reply of the stopped job is never
        // polled, so it can't land in the new directory.
        if (!job->finished)
        {
            rcJobStop(&g_App.frame, job->id);
        }
        g_App.path = target;
        rcListStart(&g_App.frame, &g_App.permanent, Str8Lit("s3:"), g_App.path, &g_App.job);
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
