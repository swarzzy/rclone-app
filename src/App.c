#define MM_SCOPE_NAME "App"

#include "App.h"
#include "FileIndex.h"
#include "Platform.h"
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

// NOTE: The real app browses the remote through the file index, on a mocked RemoteFileSource for now. The UI
// framework's test screen lives in Playground.c.

#define APP_ROW_HEIGHT 20.0f
#define APP_SIZE_WIDTH 80.0f
#define APP_MODIFIED_WIDTH 130.0f

typedef struct AppState
{
    // NOTE: permanent lives as long as the app. frame is rewound after every update.
    MemoryStack permanent;
    MemoryStack frame;
    TextContext* text;
    TextFont* font;
    UiContext* ui;
    DrawList list;

    ScriptRunner runner;

    RemoteFileSource remoteFileSource;
    FileIndex fileIndex;
    UiScroll fileListScroll;
} AppState;

static AppState g_App;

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

// NOTE: UTC, "YYYY-MM-DD HH:MM". The date is Howard Hinnant's days_from_civil inverse: years start on March 1, so the
// leap day ends a year.
static Str32 appFormatModifiedTime(i64 unixTime)
{
    i64 daysSinceEpoch = unixTime / 86400;
    i64 secondOfDay = unixTime % 86400;
    if (secondOfDay < 0)
    {
        secondOfDay += 86400;
        daysSinceEpoch -= 1;
    }
    i64 daysSinceYear0March = daysSinceEpoch + 719468;
    i64 era = (daysSinceYear0March >= 0 ? daysSinceYear0March : daysSinceYear0March - 146096) / 146097;
    i64 dayOfEra = daysSinceYear0March - era * 146097;
    i64 yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    i64 dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    i64 monthSinceMarch = (5 * dayOfYear + 2) / 153;
    i64 day = dayOfYear - (153 * monthSinceMarch + 2) / 5 + 1;
    i64 month = monthSinceMarch < 10 ? monthSinceMarch + 3 : monthSinceMarch - 9;
    i64 year = yearOfEra + era * 400 + (month <= 2);
    char text[32];
    i32 length = stbsp_snprintf(text, sizeof(text), "%04lld-%02lld-%02lld %02lld:%02lld", (long long)year, (long long)month,
        (long long)day, (long long)(secondOfDay / 3600), (long long)(secondOfDay % 3600 / 60));
    return appConvertAsciiToStr32(&g_App.frame, text, length);
}

// NOTE: A click on the column the list is sorted by flips the order; on another one sorts by it, ascending.
static void appDrawSortHeader(UiContext* ui)
{
    FileIndex* index = &g_App.fileIndex;
    static const char* sortKeyNames[FileIndexSortKey_Count] = {"name", "size", "modified"};
    char text[64];
    i32 length = stbsp_snprintf(text, sizeof(text), "Sorted by %s, %s", sortKeyNames[index->sortKey],
        index->isSortDescending ? "descending" : "ascending");
    appDrawMessage(ui, appConvertAsciiToStr32(&g_App.frame, text, length));

    FileIndexSortKey clickedSortKey = FileIndexSortKey_Count;
    uiBeginRow(ui);
    if (uiButton(ui, Str32Lit("Size"), APP_SIZE_WIDTH))
    {
        clickedSortKey = FileIndexSortKey_Size;
    }
    if (uiButton(ui, Str32Lit("Modified"), APP_MODIFIED_WIDTH))
    {
        clickedSortKey = FileIndexSortKey_Modified;
    }
    if (uiButton(ui, Str32Lit("Name"), 0))
    {
        clickedSortKey = FileIndexSortKey_Name;
    }
    uiEndRow(ui);
    if (clickedSortKey != FileIndexSortKey_Count)
    {
        b32 isSortDescending = clickedSortKey == index->sortKey && !index->isSortDescending;
        fiSetSort(index, clickedSortKey, isSortDescending);
    }
}

static b32 appDrawFileList(UiContext* ui, Str32* targetDirPath)
{
    FileIndex* index = &g_App.fileIndex;
    appDrawMessage(ui, appJoinText(&g_App.frame, Str32Lit("s3:"), index->dirPath));
    appDrawSortHeader(ui);
    // NOTE: One status line, always there, so the rows don't move when it changes and a click aims where they were.
    Str32 status = {0};
    if (index->isLoading)
    {
        status = Str32Lit("Loading...");
    }
    else if (index->entryCount < index->dirEntryCount)
    {
        char text[64];
        i32 length = stbsp_snprintf(text, sizeof(text), "Showing %u of %u entries", index->entryCount, index->dirEntryCount);
        status = appConvertAsciiToStr32(&g_App.frame, text, length);
    }
    else if (!index->entryCount)
    {
        status = Str32Lit("No files");
    }
    appDrawRowText(ui, status, TextAlign_Left, 0);

    u32 parentRowCount = index->dirPath.size != 0;
    u32 rowCount = index->entryCount + parentRowCount;
    if (!rowCount)
    {
        return 0;
    }
    b32 shouldNavigate = 0;
    uiBeginScroll(ui, Str32Lit("Files"), &g_App.fileListScroll, 0, 0, 6.0f);
    UiList list = uiBeginList(ui, rowCount, APP_ROW_HEIGHT);
    for (u32 i = list.first; i < list.end; i += 1)
    {
        // NOTE: Rows are "..", then the entries: directories first.
        b32 isParentRow = i < parentRowCount;
        FileIndexEntry* entry = isParentRow ? 0 : &index->entries[i - parentRowCount];
        Str32 entryPath = entry ? fiGetEntryPath(index, entry) : Str32Lit("");
        Str32 label = Str32Lit("..");
        if (entry && entry->isDir)
        {
            label = appJoinText(&g_App.frame, appGetLastPathPart(entryPath), Str32Lit("/"));
        }
        else if (entry)
        {
            label = appGetLastPathPart(entryPath);
        }
        uiPushIndex(ui, i);
        if (uiBeginItem(ui, label, APP_ROW_HEIGHT))
        {
            if (isParentRow)
            {
                *targetDirPath = str32GetParentPath(index->dirPath);
                shouldNavigate = 1;
            }
            else if (entry->isDir)
            {
                *targetDirPath = entryPath;
                shouldNavigate = 1;
            }
            else
            {
                LogInfo("clicked %s", utf8Text(entryPath).data);
            }
        }
        if (entry && !entry->isDir)
        {
            appDrawRowText(ui, appFormatSize(entry->size), TextAlign_Right, APP_SIZE_WIDTH);
            appDrawRowText(ui, appFormatModifiedTime(entry->modifiedTime), TextAlign_Right, APP_MODIFIED_WIDTH);
        }
        else if (entry)
        {
            // NOTE: Two cells, as a file row has, so the names line up; their labels differ, so their ids do.
            appDrawRowText(ui, Str32Lit("Folder"), TextAlign_Right, APP_SIZE_WIDTH);
            appDrawRowText(ui, Str32Lit(""), TextAlign_Right, APP_MODIFIED_WIDTH);
        }
        else
        {
            appDrawRowText(ui, Str32Lit(""), TextAlign_Right, APP_SIZE_WIDTH);
            appDrawRowText(ui, Str32Lit(" "), TextAlign_Right, APP_MODIFIED_WIDTH);
        }
        // NOTE: A name can match the size or modified time in the same row.
        uiPushIndex(ui, FileIndexSortKey_Name);
        appDrawRowText(ui, label, TextAlign_Left, 0);
        uiPopId(ui);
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
    MemoryStackMark frameStart = mmStackGetMark(&g_App.frame);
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
    mmStackRewind(&g_App.frame, frameStart);
    g_App.ui = uiCreate(&g_App.permanent, g_App.text, g_App.font);
    if (!g_App.ui)
    {
        return 0;
    }
    srunStart(&g_App.runner, &g_App.permanent, &g_App.frame, args, argCount);
    (void)systemInfo; // NOTE: Unused for now.
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    if (!remoteStack.memory)
    {
        return 0;
    }
    const char* configFileName = g_App.runner.script ? "remote-test.conf" : "remote.conf";
    remoteCreate(&g_App.remoteFileSource, remoteStack, configFileName);
    fiCreate(&g_App.fileIndex, &g_App.remoteFileSource);
    return 1;
}

b32 appUpdate(SysInput* input, f32 dt)
{
    (void)dt;
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 scriptRunning = srunBeginUpdate(&g_App.runner, g_App.ui, &frameInput);

    b32 isLoading = fiUpdate(&g_App.fileIndex);

    MemoryStackMark frameStart = mmStackGetMarkNamed(&g_App.frame, "file list");
    uiBegin(g_App.ui, &frameInput, &g_App.list);
    Str32 targetDirPath = {0};
    b32 shouldNavigate = appDrawFileList(g_App.ui, &targetDirPath);
    b32 uiChanged = uiEnd(g_App.ui);

    if (shouldNavigate)
    {
        fiOpenDir(&g_App.fileIndex, targetDirPath);
        UiScroll topScroll = {0};
        g_App.fileListScroll = topScroll;
    }

    srunEndUpdate(&g_App.runner, &g_App.frame);
    sysRecordAppStats(&g_App.permanent, &g_App.frame, g_App.ui, &g_App.list);
    mmStackRewind(&g_App.frame, frameStart);
    return uiChanged || scriptRunning || shouldNavigate || isLoading;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    srunEndRender(&g_App.runner, &g_App.frame);
}

#undef MM_SCOPE_NAME
