#include "App.h"
#include "FileIndex.h"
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

// NOTE: The real app browses the file index, filled with fake directories until a listing module fills it from the
// remote. The UI framework's test screen lives in Playground.c.

#define APP_ROW_HEIGHT 20.0f
#define APP_SIZE_WIDTH 80.0f

typedef struct AppState
{
    // NOTE: permanent lives as long as the app, and holds the path. frame is rewound after every update.
    MemoryStack permanent;
    MemoryStack frame;
    TextContext* text;
    TextFont* font;
    UiContext* ui;
    DrawList list;

    ScriptRunner runner;

    FileIndex index; // NOTE: Created on the first update, which brings the page size.
    MemoryStackMark pathStart;
    Str32 path;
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
    g_App.pathStart = mmStackGetMark(&g_App.permanent);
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

// NOTE: text is ASCII, so each byte is one character.
static Str32 appAsciiText(MemoryStack* stack, const char* text, i32 length)
{
    Str32 result = {0};
    result.data = mmStackPushAligned(stack, (uptr)length * sizeof(u32), _Alignof(u32));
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
static Str32 appFormatSize(uptr size)
{
    static const char* units[] = {"KB", "MB", "GB", "TB"};
    char text[32];
    i32 length = 0;
    if (size < 1024)
    {
        length = stbsp_snprintf(text, sizeof(text), "%llu B", (unsigned long long)size);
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
    return appAsciiText(&g_App.frame, text, length);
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

// NOTE: The last part of a path: "b" of "a/b".
static Str32 appBaseName(Str32 path)
{
    Str32 name = path;
    uptr start = path.size;
    while (start && path.data[start - 1] != '/')
    {
        start -= 1;
    }
    name.data += start;
    name.size -= start;
    return name;
}

// TODO: Fake directories until a listing module fills the index from the remote.
static void appAddFakeDirs(FileIndex* index)
{
    i64 modified = 1765000000;
    FileIndexFile bucket[] =
    {
        {.key = Str32Lit("fake-bucket/a&b.txt"), .size = 5, .modified = modified},
        {.key = Str32Lit("fake-bucket/empty.txt"), .size = 0, .modified = modified},
    };
    FileIndexFile sub[] =
    {
        {.key = Str32Lit("fake-bucket/sub/café.bin"), .size = 40, .modified = modified},
    };
    FileIndexFile deep[] =
    {
        {.key = Str32Lit("fake-bucket/sub/deep/x.txt"), .size = 7, .modified = modified},
    };
    // NOTE: Enough files for a chain of several blocks.
    FileIndexFile many[300] = {0};
    for (u32 i = 0; i < ArrayCount(many); i += 1)
    {
        char key[64];
        i32 length = stbsp_snprintf(key, sizeof(key), "fake-bucket/many/file%u.txt", i + 1);
        many[i].key = appAsciiText(&g_App.frame, key, length);
        many[i].size = 3;
        many[i].modified = modified;
    }
    b32 added = fiAddDir(index, Str32Lit("fake-bucket"), bucket, ArrayCount(bucket));
    added = added && fiAddDir(index, Str32Lit("fake-bucket/many"), many, ArrayCount(many));
    added = added && fiAddDir(index, Str32Lit("fake-bucket/sub"), sub, ArrayCount(sub));
    added = added && fiAddDir(index, Str32Lit("fake-bucket/sub/deep"), deep, ArrayCount(deep));
    if (!added)
    {
        LogError("can't add the fake directories to the file index");
    }
}

static b32 appFileList(UiContext* ui, Str32* target)
{
    appMessage(ui, appJoinText(&g_App.frame, Str32Lit("s3:"), g_App.path));
    FileIndexListing listing = fiListDir(&g_App.index, &g_App.frame, g_App.path);
    u32 entryCount = listing.dirCount + listing.fileCount;
    if (!entryCount)
    {
        appMessage(ui, Str32Lit("No files"));
    }

    u32 hasParent = g_App.path.size != 0;
    u32 rowCount = entryCount + hasParent;
    if (!rowCount)
    {
        return 0;
    }
    b32 navigate = 0;
    uiBeginScroll(ui, Str32Lit("Files"), &g_App.files, 0, 0);
    UiList list = uiBeginList(ui, rowCount, APP_ROW_HEIGHT);
    for (u32 i = list.first; i < list.end; i += 1)
    {
        // NOTE: Rows are "..", then the directories, then the files.
        u32 entry = i - hasParent;
        b32 isParent = i < hasParent;
        b32 isDir = !isParent && entry < listing.dirCount;
        FileIndexFile* file = isParent || isDir ? 0 : &listing.files[entry - listing.dirCount];
        Str32 label = Str32Lit("..");
        if (isDir)
        {
            label = appJoinText(&g_App.frame, appBaseName(listing.dirs[entry]), Str32Lit("/"));
        }
        else if (file)
        {
            label = appBaseName(file->key);
        }
        uiPushIndex(ui, i);
        if (uiBeginItem(ui, label, APP_ROW_HEIGHT))
        {
            if (isParent)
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
            else if (isDir)
            {
                *target = listing.dirs[entry];
                navigate = 1;
            }
            else
            {
                LogInfo("clicked %s", utf8Text(file->key).data);
            }
        }
        if (file)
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
    (void)dt;
    if (!g_App.index.blocks.pageSize)
    {
        g_App.index = fiCreate(input->pageSize);
        appAddFakeDirs(&g_App.index);
    }

    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 scriptRunning = srunBeginUpdate(&g_App.runner, g_App.ui, &frameInput);

    uiBegin(g_App.ui, &frameInput, &g_App.list);
    Str32 target = {0};
    b32 navigate = appFileList(g_App.ui, &target);
    b32 changed = uiEnd(g_App.ui);

    if (navigate)
    {
        // NOTE: The parent path points into the old path, which the rewind frees: copy it to frame first.
        Str32 none = {0};
        target = appJoinText(&g_App.frame, target, none);
        mmStackRewind(&g_App.permanent, g_App.pathStart);
        g_App.path = appJoinText(&g_App.permanent, target, none);
        UiScroll scroll = {0};
        g_App.files = scroll;
    }

    srunEndUpdate(&g_App.runner, &g_App.frame);
    mmStackRewind(&g_App.frame, g_FrameStart);
    return changed || scriptRunning || navigate;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    srunEndRender(&g_App.runner, &g_App.frame);
}
