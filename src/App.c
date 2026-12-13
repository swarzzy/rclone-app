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

    FileIndex fileIndex;
    MemoryStackMark currentDirPathStackMark;
    Str32 currentDirPath;
    UiScroll fileListScroll;
} AppState;

static AppState g_App;
static const MemoryStackMark g_FrameStart = {0}; // NOTE: The empty stack, to rewind the frame stack to.

static void appDrawRowText(UiContext* ui, Str32 text, TextAlign align, f32 width)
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
static void appDrawMessage(UiContext* ui, Str32 text)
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
static Str32 appConvertAsciiToStr32(MemoryStack* stack, const char* text, i32 length)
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
    return appConvertAsciiToStr32(&g_App.frame, text, length);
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
static Str32 appGetLastPathPart(Str32 path)
{
    Str32 name = path;
    uptr nameStartIndex = path.size;
    while (nameStartIndex && path.data[nameStartIndex - 1] != '/')
    {
        nameStartIndex -= 1;
    }
    name.data += nameStartIndex;
    name.size -= nameStartIndex;
    return name;
}

// TODO: Fake directories until a listing module fills the index from the remote.
static void appAddFakeDirs(FileIndex* index)
{
    i64 modifiedTime = 1765000000;
    FileIndexFile bucketFiles[] =
    {
        {.key = Str32Lit("fake-bucket/a&b.txt"), .size = 5, .modifiedTime = modifiedTime},
        {.key = Str32Lit("fake-bucket/empty.txt"), .size = 0, .modifiedTime = modifiedTime},
    };
    FileIndexFile subFiles[] =
    {
        {.key = Str32Lit("fake-bucket/sub/café.bin"), .size = 40, .modifiedTime = modifiedTime},
    };
    FileIndexFile deepFiles[] =
    {
        {.key = Str32Lit("fake-bucket/sub/deep/x.txt"), .size = 7, .modifiedTime = modifiedTime},
    };
    // NOTE: Enough files for a chain of several blocks.
    FileIndexFile manyFiles[300] = {0};
    for (u32 i = 0; i < ArrayCount(manyFiles); i += 1)
    {
        char keyText[64];
        i32 length = stbsp_snprintf(keyText, sizeof(keyText), "fake-bucket/many/file%u.txt", i + 1);
        manyFiles[i].key = appConvertAsciiToStr32(&g_App.frame, keyText, length);
        manyFiles[i].size = 3;
        manyFiles[i].modifiedTime = modifiedTime;
    }
    b32 wereAllFakeDirsAdded = fiAddDir(index, Str32Lit("fake-bucket"), bucketFiles, ArrayCount(bucketFiles));
    wereAllFakeDirsAdded = wereAllFakeDirsAdded && fiAddDir(index, Str32Lit("fake-bucket/many"), manyFiles, ArrayCount(manyFiles));
    wereAllFakeDirsAdded = wereAllFakeDirsAdded && fiAddDir(index, Str32Lit("fake-bucket/sub"), subFiles, ArrayCount(subFiles));
    wereAllFakeDirsAdded = wereAllFakeDirsAdded && fiAddDir(index, Str32Lit("fake-bucket/sub/deep"), deepFiles, ArrayCount(deepFiles));
    if (!wereAllFakeDirsAdded)
    {
        LogError("can't add the fake directories to the file index");
    }
}

static b32 appDrawFileList(UiContext* ui, Str32* targetDirPath)
{
    appDrawMessage(ui, appJoinText(&g_App.frame, Str32Lit("s3:"), g_App.currentDirPath));
    FileIndexListing listing = fiListDir(&g_App.fileIndex, &g_App.frame, g_App.currentDirPath);
    u32 entryCount = listing.childDirCount + listing.fileCount;
    if (!entryCount)
    {
        appDrawMessage(ui, Str32Lit("No files"));
    }

    u32 parentRowCount = g_App.currentDirPath.size != 0;
    u32 rowCount = entryCount + parentRowCount;
    if (!rowCount)
    {
        return 0;
    }
    b32 shouldNavigate = 0;
    uiBeginScroll(ui, Str32Lit("Files"), &g_App.fileListScroll, 0, 0);
    UiList list = uiBeginList(ui, rowCount, APP_ROW_HEIGHT);
    for (u32 i = list.first; i < list.end; i += 1)
    {
        // NOTE: Rows are "..", then the directories, then the files.
        u32 entryIndex = i - parentRowCount;
        b32 isParentRow = i < parentRowCount;
        b32 isDirRow = !isParentRow && entryIndex < listing.childDirCount;
        FileIndexFile* file = isParentRow || isDirRow ? 0 : &listing.files[entryIndex - listing.childDirCount];
        Str32 label = Str32Lit("..");
        if (isDirRow)
        {
            label = appJoinText(&g_App.frame, appGetLastPathPart(listing.childDirNames[entryIndex]), Str32Lit("/"));
        }
        else if (file)
        {
            label = appGetLastPathPart(file->key);
        }
        uiPushIndex(ui, i);
        if (uiBeginItem(ui, label, APP_ROW_HEIGHT))
        {
            if (isParentRow)
            {
                Str32 parentDirPath = g_App.currentDirPath;
                while (parentDirPath.size && parentDirPath.data[parentDirPath.size - 1] != '/')
                {
                    parentDirPath.size -= 1;
                }
                if (parentDirPath.size)
                {
                    parentDirPath.size -= 1;
                }
                *targetDirPath = parentDirPath;
                shouldNavigate = 1;
            }
            else if (isDirRow)
            {
                *targetDirPath = listing.childDirNames[entryIndex];
                shouldNavigate = 1;
            }
            else
            {
                LogInfo("clicked %s", utf8Text(file->key).data);
            }
        }
        if (file)
        {
            appDrawRowText(ui, appFormatSize(file->size), TextAlign_Right, APP_SIZE_WIDTH);
        }
        appDrawRowText(ui, label, TextAlign_Left, 0);
        uiEndItem(ui);
        uiPopId(ui);
    }
    uiEndList(ui, list);
    uiEndScroll(ui);
    return shouldNavigate;
}

b32 appInit(const SysInfo* systemInfo, Str8 exeDirectory, Str8* args, u32 argCount)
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
    g_App.currentDirPathStackMark = mmStackGetMark(&g_App.permanent);
    g_App.fileIndex = fiCreateIndex(systemInfo->pageSize);
    appAddFakeDirs(&g_App.fileIndex);
    mmStackRewind(&g_App.frame, g_FrameStart);
    return 1;
}

b32 appUpdate(SysInput* input, f32 dt)
{
    (void)dt;
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 scriptRunning = srunBeginUpdate(&g_App.runner, g_App.ui, &frameInput);

    uiBegin(g_App.ui, &frameInput, &g_App.list);
    Str32 targetDirPath = {0};
    b32 shouldNavigate = appDrawFileList(g_App.ui, &targetDirPath);
    b32 uiChanged = uiEnd(g_App.ui);

    if (shouldNavigate)
    {
        // NOTE: The parent path points into the old path, which the rewind frees: copy it to frame first.
        Str32 emptyText = {0};
        targetDirPath = appJoinText(&g_App.frame, targetDirPath, emptyText);
        mmStackRewind(&g_App.permanent, g_App.currentDirPathStackMark);
        g_App.currentDirPath = appJoinText(&g_App.permanent, targetDirPath, emptyText);
        UiScroll topScroll = {0};
        g_App.fileListScroll = topScroll;
    }

    srunEndUpdate(&g_App.runner, &g_App.frame);
    mmStackRewind(&g_App.frame, g_FrameStart);
    return uiChanged || scriptRunning || shouldNavigate;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    srunEndRender(&g_App.runner, &g_App.frame);
}
