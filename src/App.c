#define MM_SCOPE_NAME "App"

#include "App.h"
#include "FileIndex.h"
#include "Image.h"
#include "Ini.h"
#include "Platform.h"
#include "Ui.h"
#include "ScriptRunner.h"
#include "Strings.h"
#include "Transfer.h"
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

// NOTE: The real app browses the selected remote through the file index and copies files through the transfer
// queue. The UI framework's test screen lives in Playground.c.

#define APP_ROW_HEIGHT 20.0f
#define APP_ICON_SIZE 20.0f
#define APP_MODIFIED_WIDTH 150.0f
#define APP_TYPE_WIDTH 120.0f
#define APP_SIZE_WIDTH 90.0f
#define APP_BUTTON_WIDTH 80.0f
#define APP_WIDE_BUTTON_WIDTH 100.0f
#define APP_TEXT_COLOR DrawColor(225, 227, 232, 255)
#define APP_ERROR_COLOR DrawColor(224, 163, 90, 255)
#define APP_BUTTON_HEIGHT 28.0f // NOTE: The UI's widget height.
#define APP_NO_SELECTION_ANCHOR 0xffffffffu

#define APP_MAX_REMOTES 16
#define APP_REMOTE_NAME_CAPACITY 64
#define APP_REMOTE_FIELD_CAPACITY 256

typedef enum AppRemoteField
{
    AppRemoteField_Name,
    AppRemoteField_Endpoint,
    AppRemoteField_Region,
    AppRemoteField_AccessKeyId,
    AppRemoteField_Secret,
    AppRemoteField_Bucket,
    AppRemoteField_Count
} AppRemoteField;

typedef struct AppRemote
{
    u32 fields[AppRemoteField_Count][APP_REMOTE_FIELD_CAPACITY];
    uptr lengths[AppRemoteField_Count];
} AppRemote;

static const char* const g_RemoteKeys[AppRemoteField_Count] =
{
    [AppRemoteField_Endpoint] = "endpoint",
    [AppRemoteField_Region] = "region",
    [AppRemoteField_AccessKeyId] = "access_key_id",
    [AppRemoteField_Secret] = "secret",
    [AppRemoteField_Bucket] = "bucket",
};

// NOTE: Starts an encrypted value in remotes.ini; sysProtectText's base64 follows.
#define APP_PROTECTED_PREFIX "dpapi:"
// NOTE: Bytes. Room for what DPAPI adds to a value; a value that still doesn't fit fails the save.
#define APP_PROTECTION_OVERHEAD 512

// NOTE: A transfer of the batch the user just chose, held until the overwrite prompt has answered for every
// existing target.
typedef struct AppPendingTransfer
{
    TransferDirection direction;
    Str32 remotePath;
    Str32 localPath;
    uptr size;
    b32 doesTargetExist; // NOTE: Cleared once the prompt answers for it.
    b32 isSkipped;
} AppPendingTransfer;

typedef struct AppState
{
    // NOTE: permanent lives as long as the app. frame and secondFrame are rewound after every update.
    MemoryStack permanent;
    MemoryStack frame;
    MemoryStack secondFrame; // NOTE: Scratch beside frame, for results left while frame is scratch (Scratch).
    // NOTE: General-purpose 64 KB blocks that live as long as the app.
    BlockAllocator blocks;
    TextContext* text;
    TextFont* font;
    UiContext* ui;
    DrawList list;

    ScriptRunner runner;
    b32 isScript;

    Str8 remotesPath;
    Str8 appSettingsPath;
    b32 canWriteRemotes;
    b32 canWriteAppSettings;
    AppRemote remotes[APP_MAX_REMOTES];
    u32 remoteCount;
    u32 selectedRemote;
    AppRemote remoteDraft;
    u32 editedRemote;
    UiScroll remoteFormScroll;
    b32 isRemoteSetupShown;
    b32 isSecretShown;
    Str32 remoteError;

    RemoteFileSource remoteFileSource;
    FileIndex fileIndex;
    UiScroll fileListScroll;
    UiIcon folderIcon;
    UiIcon fileIcon;
    u32 selectionAnchor; // NOTE: The entry Shift+click selects from, or APP_NO_SELECTION_ANCHOR.

    TransferQueue transferQueue;
    Str8 dirMarkerPath; // NOTE: A zero-byte file beside the exe, uploaded as a folder's ".dir".
    Str32 transferError;
    b32 areTransfersShown;
    u32 transferTab;
    UiScroll transferListScroll[3];
    UiScroll transfersBodyScroll; // NOTE: Only pads the Transfers window; it never scrolls.
    UiScroll promptScroll; // NOTE: Only pads the overwrite prompt.
    MemoryStack pendingStack;
    MemoryStackMark pendingStart;
    AppPendingTransfer* pendingTransfers;
    u32 pendingTransferCount;
    u32 promptedTransferIndex; // NOTE: The pending transfer the overwrite prompt asks about.
    Str32 pendingDirMarkerPath; // NOTE: The ".dir" an upload batch adds to its folder with the first file it sends.
    b32 isOverwritePromptShown;
    b32 shouldApplyToRemaining;
} AppState;

static AppState g_App;

static void appDrawRowText(UiContext* ui, Str32 text, TextAlign align, f32 width, f32 height, u32 color)
{
    TextStyle style =
    {
        .font = g_App.font,
        .size = 14.0f,
        .color = color,
        .align = align,
        .valign = TextVAlign_Center,
    };
    uiText(ui, text, &style, width, height);
}

// NOTE: A status or an error, wrapped to the window's width.
static void appDrawMessage(UiContext* ui, Str32 text, u32 color)
{
    TextStyle style =
    {
        .font = g_App.font,
        .size = 14.0f,
        .color = color,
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

// NOTE: The last part of a local path: "b.txt" of "C:\\a\\b.txt".
static Str32 appGetLastLocalPathPart(Str32 path)
{
    Str32 name = path;
    uptr nameStartIndex = path.size;
    while (nameStartIndex && path.data[nameStartIndex - 1] != '\\' && path.data[nameStartIndex - 1] != '/')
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

// NOTE: "JPG File" for "a.jpg", as Explorer's Type column shows it; "File" with no extension.
static Str32 appGetFileType(Str32 name)
{
    uptr dotIndex = name.size;
    while (dotIndex && name.data[dotIndex - 1] != '.')
    {
        dotIndex -= 1;
    }
    if (dotIndex <= 1 || dotIndex == name.size)
    {
        return Str32Lit("File");
    }
    Str32 extension =
    {
        .data = name.data + dotIndex,
        .size = name.size - dotIndex,
    };
    Str32 type = appJoinText(&g_App.frame, extension, Str32Lit(" File"));
    for (uptr i = 0; i < extension.size && type.data; i += 1)
    {
        if (type.data[i] >= 'a' && type.data[i] <= 'z')
        {
            type.data[i] -= 'a' - 'A';
        }
    }
    return type;
}

// NOTE: The column the list is sorted by gets an arrow.
static Str32 appGetSortLabel(Str32 label, FileIndexSortKey sortKey)
{
    FileIndex* index = &g_App.fileIndex;
    if (index->sortKey != sortKey)
    {
        return label;
    }
    // NOTE: ASCII: the font has no triangles.
    return appJoinText(&g_App.frame, label, index->isSortDescending ? Str32Lit(" v") : Str32Lit(" ^"));
}

// NOTE: The name column takes what the fixed columns leave.
static f32 appGetNameWidth(UiContext* ui)
{
    f32 fixedWidth = APP_MODIFIED_WIDTH + APP_TYPE_WIDTH + APP_SIZE_WIDTH + 3.0f * UI_SPACING;
    return fMax(uiGetRemainingLayoutWidth(ui) - fixedWidth, 1.0f);
}

// NOTE: A click on the column the list is sorted by flips the order; on another one sorts by it, ascending.
static void appDrawColumnHeader(UiContext* ui)
{
    FileIndex* index = &g_App.fileIndex;
    FileIndexSortKey clickedSortKey = FileIndexSortKey_Count;
    uiBeginRow(ui);
    if (uiButton(ui, appGetSortLabel(Str32Lit("Name"), FileIndexSortKey_Name), appGetNameWidth(ui)))
    {
        clickedSortKey = FileIndexSortKey_Name;
    }
    if (uiButton(ui, appGetSortLabel(Str32Lit("Date modified"), FileIndexSortKey_Modified), APP_MODIFIED_WIDTH))
    {
        clickedSortKey = FileIndexSortKey_Modified;
    }
    // NOTE: Drawn as a header cell, but there is no sort by type.
    uiDisabledButton(ui, Str32Lit("Type"), APP_TYPE_WIDTH);
    if (uiButton(ui, appGetSortLabel(Str32Lit("Size"), FileIndexSortKey_Size), APP_SIZE_WIDTH))
    {
        clickedSortKey = FileIndexSortKey_Size;
    }
    uiEndRow(ui);
    if (clickedSortKey != FileIndexSortKey_Count)
    {
        b32 isSortDescending = clickedSortKey == index->sortKey && !index->isSortDescending;
        fiSetSort(index, clickedSortKey, isSortDescending);
        g_App.selectionAnchor = APP_NO_SELECTION_ANCHOR;
    }
}

// NOTE: One cell of a row. Each cell has its own id scope, since a name can match another cell's text.
static void appDrawCell(UiContext* ui, u32 column, Str32 text, TextAlign align, f32 width, f32 height)
{
    uiPushIndex(ui, column);
    appDrawRowText(ui, text, align, width, height, APP_TEXT_COLOR);
    uiPopId(ui);
}

// NOTE: Explorer-style: a click selects the file alone, Ctrl+click adds or removes it, Shift+click selects the files
// from the last clicked one.
static void appSelectFile(const SysInput* input, u32 clickedIndex)
{
    FileIndex* index = &g_App.fileIndex;
    FileIndexEntry* clicked = &index->entries[clickedIndex];
    if (sysGetKeyDown(input, Key_Ctrl))
    {
        clicked->isSelected = !clicked->isSelected;
        g_App.selectionAnchor = clickedIndex;
        return;
    }
    b32 isRange = sysGetKeyDown(input, Key_Shift) && g_App.selectionAnchor < index->entryCount;
    u32 rangeFirst = clickedIndex;
    u32 rangeLast = clickedIndex;
    if (isRange)
    {
        rangeFirst = g_App.selectionAnchor < clickedIndex ? g_App.selectionAnchor : clickedIndex;
        rangeLast = g_App.selectionAnchor < clickedIndex ? clickedIndex : g_App.selectionAnchor;
    }
    else
    {
        g_App.selectionAnchor = clickedIndex;
    }
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        FileIndexEntry* entry = &index->entries[i];
        entry->isSelected = !entry->isDir && i >= rangeFirst && i <= rangeLast;
    }
}

static void appDrawFileRows(UiContext* ui, const SysInput* input, Str32* targetDirPath, b32* shouldNavigate)
{
    FileIndex* index = &g_App.fileIndex;
    u32 parentRowCount = index->dirPath.size > index->rootPathLength;
    u32 rowCount = index->entryCount + parentRowCount;
    UiList list = uiBeginList(ui, rowCount, APP_ROW_HEIGHT);
    for (u32 i = list.first; i < list.end; i += 1)
    {
        // NOTE: Rows are "..", then the entries: directories first.
        b32 isParentRow = i < parentRowCount;
        FileIndexEntry* entry = isParentRow ? 0 : &index->entries[i - parentRowCount];
        Str32 entryPath = entry ? fiGetEntryPath(index, entry) : Str32Lit("");
        Str32 name = entry ? appGetLastPathPart(entryPath) : Str32Lit("..");
        uiPushIndex(ui, i);
        if (uiBeginItem(ui, name, APP_ROW_HEIGHT, entry && entry->isSelected))
        {
            if (isParentRow)
            {
                *targetDirPath = str32GetParentPath(index->dirPath);
                *shouldNavigate = 1;
            }
            else if (entry->isDir)
            {
                *targetDirPath = entryPath;
                *shouldNavigate = 1;
            }
            else
            {
                appSelectFile(input, i - parentRowCount);
            }
        }
        b32 isFile = entry && !entry->isDir;
        uiIcon(ui, Str32Lit("Icon"), isFile ? g_App.fileIcon : g_App.folderIcon);
        appDrawCell(ui, 0, name, TextAlign_Left, fMax(appGetNameWidth(ui), 1.0f), APP_ROW_HEIGHT);
        appDrawCell(ui, 1, isFile ? appFormatModifiedTime(entry->modifiedTime) : Str32Lit(""), TextAlign_Left, APP_MODIFIED_WIDTH, APP_ROW_HEIGHT);
        Str32 type = Str32Lit("");
        if (entry)
        {
            type = isFile ? appGetFileType(name) : Str32Lit("File folder");
        }
        appDrawCell(ui, 2, type, TextAlign_Left, APP_TYPE_WIDTH, APP_ROW_HEIGHT);
        appDrawCell(ui, 3, isFile ? appFormatSize(entry->size) : Str32Lit(""), TextAlign_Right, APP_SIZE_WIDTH, APP_ROW_HEIGHT);
        uiEndItem(ui);
        uiPopId(ui);
    }
    uiEndList(ui, list);
}

// NOTE: Every transfer runs on the selected remote: it stays fixed while one is pending or running.
static b32 appAreTransfersActive(void)
{
    return g_App.transferQueue.runningCount || g_App.transferQueue.pending.entryCount;
}

static Str32 appGetHistoryWarning(void)
{
    TransferQueue* queue = &g_App.transferQueue;
    Str32 warning = {0};
    if (queue->done.wasClearedAsCorrupt && queue->failed.wasClearedAsCorrupt)
    {
        warning = Str32Lit("Done and Failed history exceeded size limits and were cleared.");
    }
    else if (queue->done.wasClearedAsCorrupt)
    {
        warning = Str32Lit("Done history exceeded size limits and was cleared.");
    }
    else if (queue->failed.wasClearedAsCorrupt)
    {
        warning = Str32Lit("Failed history exceeded size limits and was cleared.");
    }

    if (queue->done.hasFileError || queue->failed.hasFileError)
    {
        if (warning.size)
        {
            return appJoinText(&g_App.frame, warning, Str32Lit(" Couldn't read or save transfer history."));
        }
        return Str32Lit("Couldn't read or save transfer history.");
    }
    return warning;
}

// NOTE: Explorer-style: the path, column headers, the rows, and a status line at the bottom. A failed listing shows
// its error in place of the rows; ".." still works, as it does while a listing loads.
static void appDrawFileList(UiContext* ui, const SysInput* input, Str32* targetDirPath, b32* shouldNavigate, b32* shouldEditRemote,
    b32* shouldUpload, b32* shouldDownload)
{
    FileIndex* index = &g_App.fileIndex;
    u32 selectedCount = 0;
    uptr selectedSize = 0;
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        selectedCount += index->entries[i].isSelected;
        selectedSize += index->entries[i].isSelected ? index->entries[i].size : 0;
    }
    uiBeginRow(ui);
    if (uiButton(ui, Str32Lit("Refresh"), APP_BUTTON_WIDTH))
    {
        *targetDirPath = index->dirPath;
        *shouldNavigate = 1;
    }
    // NOTE: Uploads go into a loaded bucket folder: its listing says which names exist already, so not one cut at the
    // index's cap.
    if (index->dirPath.size && !index->isLoading && !index->error.size && index->entryCount == index->dirEntryCount)
    {
        *shouldUpload = uiButton(ui, Str32Lit("Upload..."), 90.0f);
    }
    else
    {
        uiDisabledButton(ui, Str32Lit("Upload..."), 90.0f);
    }
    if (selectedCount)
    {
        *shouldDownload = uiButton(ui, Str32Lit("Download..."), 100.0f);
    }
    else
    {
        uiDisabledButton(ui, Str32Lit("Download..."), 100.0f);
    }
    uiEndRow(ui);
    Str32 path = appJoinText(&g_App.frame, Str32Lit("s3:"), index->dirPath);
    appDrawMessage(ui, path, APP_TEXT_COLOR);
    appDrawColumnHeader(ui);

    // NOTE: The status line, then the transfers bar.
    f32 statusHeight = APP_ROW_HEIGHT + APP_BUTTON_HEIGHT + 2.0f * UI_SPACING;
    if (appGetHistoryWarning().size)
    {
        statusHeight += APP_ROW_HEIGHT + UI_SPACING;
    }
    f32 listHeight = fMax(uiGetRemainingLayoutHeight(ui) - statusHeight, APP_ROW_HEIGHT);
    uiBeginScroll(ui, Str32Lit("Files"), &g_App.fileListScroll, 0, listHeight, 6.0f);
    appDrawFileRows(ui, input, targetDirPath, shouldNavigate);
    if (index->error.size)
    {
        appDrawMessage(ui, appJoinText(&g_App.frame, Str32Lit("Couldn't list "), path), APP_ERROR_COLOR);
        appDrawMessage(ui, index->error, APP_TEXT_COLOR);
        uiBeginRow(ui);
        if (uiButton(ui, Str32Lit("Retry"), APP_BUTTON_WIDTH))
        {
            *targetDirPath = index->dirPath;
            *shouldNavigate = 1;
        }
        if (appAreTransfersActive())
        {
            uiDisabledButton(ui, Str32Lit("Edit remote"), APP_WIDE_BUTTON_WIDTH);
        }
        else if (uiButton(ui, Str32Lit("Edit remote"), APP_WIDE_BUTTON_WIDTH))
        {
            *shouldEditRemote = 1;
        }
        uiEndRow(ui);
    }
    uiEndScroll(ui);

    Str32 status = {0};
    u32 statusColor = APP_TEXT_COLOR;
    char text[96];
    if (index->isLoading)
    {
        status = Str32Lit("Loading...");
    }
    else if (index->error.size)
    {
        status = Str32Lit("Listing failed");
        statusColor = APP_ERROR_COLOR;
    }
    else if (index->entryCount < index->dirEntryCount)
    {
        i32 length = stbsp_snprintf(text, sizeof(text), "Showing %u of %u entries", index->entryCount, index->dirEntryCount);
        status = appConvertAsciiToStr32(&g_App.frame, text, length);
    }
    else
    {
        i32 length = stbsp_snprintf(text, sizeof(text), index->entryCount == 1 ? "%u entry" : "%u entries", index->entryCount);
        status = appConvertAsciiToStr32(&g_App.frame, text, length);
    }
    if (selectedCount)
    {
        i32 length = stbsp_snprintf(text, sizeof(text), "%u selected (", selectedCount);
        Str32 selected = appJoinText(&g_App.frame, appConvertAsciiToStr32(&g_App.frame, text, length), appFormatSize(selectedSize));
        status = appJoinText(&g_App.frame, appJoinText(&g_App.frame, selected, Str32Lit(") - ")), status);
    }
    appDrawRowText(ui, status, TextAlign_Left, 0, APP_ROW_HEIGHT, statusColor);
}

static Str32 appGetRemoteField(AppRemote* remote, AppRemoteField field)
{
    Str32 value = {.data = remote->fields[field], .size = remote->lengths[field]};
    return value;
}

static b32 appHasFieldText(Str32 value)
{
    for (uptr i = 0; i < value.size; i += 1)
    {
        if (value.data[i] > ' ')
        {
            return 1;
        }
    }
    return 0;
}

static b32 appIsValidRemoteName(Str32 name)
{
    if (!appHasFieldText(name))
    {
        return 0;
    }
    for (uptr i = 0; i < name.size; i += 1)
    {
        if (name.data[i] < ' ' || name.data[i] == '[' || name.data[i] == ']')
        {
            return 0;
        }
    }
    return 1;
}

static u32 appFindRemote(Str32 name)
{
    for (u32 index = 0; index < g_App.remoteCount; index += 1)
    {
        if (str32Equals(name, appGetRemoteField(&g_App.remotes[index], AppRemoteField_Name)))
        {
            return index;
        }
    }
    return g_App.remoteCount;
}

static b32 appReadRemoteField(MemoryStack* scratch, Str8 bytes, uptr capacity, Str32* text)
{
    if (!bytes.size)
    {
        return 1;
    }
    if (bytes.size > capacity * UTF8_MAX_BYTES || memchr(bytes.data, 0, bytes.size) ||
        memchr(bytes.data, '\r', bytes.size))
    {
        return 0;
    }
    Str32 decoded = utf8ToStr32(scratch, bytes);
    if (!decoded.data || decoded.size > capacity)
    {
        return 0;
    }
    // NOTE: The decoder replaces malformed UTF-8. Never write those replacements back over the source.
    Str8 encoded = utf8FromStr32(scratch, decoded);
    if (encoded.size != bytes.size || memcmp(encoded.data, bytes.data, bytes.size) != 0)
    {
        return 0;
    }
    *text = decoded;
    return 1;
}

static b32 appIsProtectedField(u32 field)
{
    return field == AppRemoteField_AccessKeyId || field == AppRemoteField_Secret;
}

static b32 appWriteRemotes(u32 editedIndex, AppRemote* replacement);

static void appLoadRemoteSettings(void)
{
    MemoryStack* scratch = &g_App.frame;
    MemoryStackMark mark = mmStackGetMark(scratch);
    SysReadFileResult remotesFile = sysReadFile(scratch, g_App.remotesPath);
    if (remotesFile.wasRead)
    {
        IniReader reader = {.remaining = remotesFile.data};
        g_App.canWriteRemotes = 1;
        AppRemote* remote = 0;
        u32 fieldsSeen = 0;
        b32 hasPlainKey = 0;
        b32 hasLostKey = 0;
        IniEntry entry = {0};
        while (iniReadNext(&reader, &entry))
        {
            MemoryStackMark entryMark = mmStackGetMark(scratch);
            if (entry.isSection)
            {
                remote = 0;
                fieldsSeen = 0;
                Str32 name = {0};
                if (g_App.remoteCount < APP_MAX_REMOTES &&
                    appReadRemoteField(scratch, entry.value, APP_REMOTE_NAME_CAPACITY, &name) && appIsValidRemoteName(name) &&
                    appFindRemote(name) == g_App.remoteCount)
                {
                    remote = &g_App.remotes[g_App.remoteCount];
                    g_App.remoteCount += 1;
                    memcpy(remote->fields[AppRemoteField_Name], name.data, name.size * sizeof(u32));
                    remote->lengths[AppRemoteField_Name] = name.size;
                }
                else
                {
                    g_App.canWriteRemotes = 0;
                }
            }
            else
            {
                u32 field = AppRemoteField_Endpoint;
                while (field < AppRemoteField_Count && !iniEquals(entry.key, g_RemoteKeys[field]))
                {
                    field += 1;
                }
                Str8 value = entry.value;
                if (appIsProtectedField(field) && value.size)
                {
                    Str8 prefix = Str8Lit(APP_PROTECTED_PREFIX);
                    if (value.size >= prefix.size && memcmp(value.data, prefix.data, prefix.size) == 0)
                    {
                        Str8 protectedText =
                        {
                            .data = value.data + prefix.size,
                            .size = value.size - prefix.size,
                        };
                        Str8 noText = {0};
                        value = noText;
                        hasLostKey |= !sysUnprotectText(scratch, protectedText, &value);
                    }
                    else
                    {
                        hasPlainKey = 1;
                    }
                }

                Str32 text = {0};
                u32 fieldBit = 1u << field;
                if (remote && field < AppRemoteField_Count && !(fieldsSeen & fieldBit) &&
                    appReadRemoteField(scratch, value, APP_REMOTE_FIELD_CAPACITY, &text))
                {
                    if (text.size)
                    {
                        memcpy(remote->fields[field], text.data, text.size * sizeof(u32));
                    }
                    remote->lengths[field] = text.size;
                    fieldsSeen |= fieldBit;
                }
                else
                {
                    g_App.canWriteRemotes = 0;
                }
            }
            mmStackRewind(scratch, entryMark);
        }
        g_App.canWriteRemotes &= !reader.hasInvalidLine;

        // NOTE: Writing drops the keys that didn't decrypt, so leave that to the user's next save.
        if (hasLostKey)
        {
            g_App.remoteError = Str32Lit("Couldn't decrypt some saved keys. Edit the remote and enter them again.");
        }
        else if (hasPlainKey && !appWriteRemotes(g_App.remoteCount, 0))
        {
            LogError("can't encrypt the keys in remotes.ini");
        }
    }
    else
    {
        g_App.canWriteRemotes = remotesFile.isMissing;
    }

    mmStackRewind(scratch, mark);
    mark = mmStackGetMark(scratch);
    SysReadFileResult settingsFile = sysReadFile(scratch, g_App.appSettingsPath);
    if (settingsFile.wasRead)
    {
        IniReader settingsReader = {.remaining = settingsFile.data};
        g_App.canWriteAppSettings = 1;
        IniEntry entry = {0};
        b32 isAppSection = 0;
        b32 hasAppSection = 0;
        b32 hasSelection = 0;
        while (iniReadNext(&settingsReader, &entry))
        {
            if (entry.isSection)
            {
                isAppSection = iniEquals(entry.value, "app");
                g_App.canWriteAppSettings &= isAppSection && !hasAppSection;
                hasAppSection |= isAppSection;
            }
            else
            {
                Str32 name = {0};
                if (isAppSection && !hasSelection && iniEquals(entry.key, "selected") &&
                    appReadRemoteField(scratch, entry.value, APP_REMOTE_NAME_CAPACITY, &name))
                {
                    u32 index = appFindRemote(name);
                    g_App.selectedRemote = index < g_App.remoteCount ? index : 0;
                    hasSelection = 1;
                }
                else
                {
                    g_App.canWriteAppSettings = 0;
                }
            }
        }
        g_App.canWriteAppSettings &= !settingsReader.hasInvalidLine;
    }
    else
    {
        g_App.canWriteAppSettings = settingsFile.isMissing;
    }
    mmStackRewind(scratch, mark);
}

// NOTE: Write the proposed list before changing the live list. A null replacement deletes the indexed remote; with
// editedIndex = remoteCount it writes the live list as it is.
static b32 appWriteRemotes(u32 editedIndex, AppRemote* replacement)
{
    if (!g_App.canWriteRemotes)
    {
        return 0;
    }
    MemoryStack* scratch = &g_App.frame;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "remote settings output");
    // NOTE: Base64 takes 4 bytes for every 3. The 32 are for the key name and the prefix.
    uptr fieldSize = (APP_REMOTE_FIELD_CAPACITY * UTF8_MAX_BYTES + APP_PROTECTION_OVERHEAD) * 4 / 3 + 32;
    IniWriter writer = {.capacity = APP_MAX_REMOTES * AppRemoteField_Count * fieldSize};
    writer.buffer = mmStackPush(scratch, writer.capacity);
    b32 ok = writer.buffer != 0;
    u32 count = g_App.remoteCount + (editedIndex == g_App.remoteCount);
    for (u32 index = 0; ok && index < count; index += 1)
    {
        AppRemote* remote = index == editedIndex ? replacement : &g_App.remotes[index];
        if (!remote)
        {
            continue;
        }
        Str8 name = utf8FromStr32(scratch, appGetRemoteField(remote, AppRemoteField_Name));
        ok = iniWriteSection(&writer, name);
        for (u32 field = AppRemoteField_Endpoint; ok && field < AppRemoteField_Count; field += 1)
        {
            const char* key = g_RemoteKeys[field];
            Str8 keyText = {.data = (u8*)key, .size = strlen(key)};
            Str32 text = appGetRemoteField(remote, field);
            Str8 value = utf8FromStr32(scratch, text);
            ok = !text.size || value.data;
            if (ok && appIsProtectedField(field) && value.size)
            {
                Str8 protectedText = {0};
                ok = sysProtectText(scratch, value, &protectedText);
                value = str8Concat(scratch, Str8Lit(APP_PROTECTED_PREFIX), protectedText);
                ok = ok && value.data;
            }
            ok = ok && iniWriteValue(&writer, keyText, value);
        }
    }
    Str8 bytes = {.data = writer.buffer, .size = writer.size};
    ok = ok && sysWriteFile(scratch, g_App.remotesPath, bytes);
    mmStackRewind(scratch, mark);
    return ok;
}

static b32 appWriteSelectedRemote(u32 index)
{
    if (!g_App.canWriteAppSettings)
    {
        return 0;
    }
    MemoryStack* scratch = &g_App.frame;
    MemoryStackMark mark = mmStackGetMark(scratch);
    Str32 name = {0};
    if (index < g_App.remoteCount)
    {
        name = appGetRemoteField(&g_App.remotes[index], AppRemoteField_Name);
    }
    Str8 value = utf8FromStr32(scratch, name);
    u8 buffer[APP_REMOTE_NAME_CAPACITY * UTF8_MAX_BYTES + 32];
    IniWriter writer = {.buffer = buffer, .capacity = sizeof(buffer)};
    b32 ok = (!name.size || value.data) && iniWriteSection(&writer, Str8Lit("app")) &&
        iniWriteValue(&writer, Str8Lit("selected"), value);
    Str8 bytes = {.data = buffer, .size = writer.size};
    ok = ok && sysWriteFile(scratch, g_App.appSettingsPath, bytes);
    mmStackRewind(scratch, mark);
    return ok;
}

// NOTE: The texts point into the remote.
static RemoteConnection appGetSelectedConnection(void)
{
    AppRemote* remote = &g_App.remotes[g_App.selectedRemote];
    RemoteConnection connection =
    {
        .endpoint = appGetRemoteField(remote, AppRemoteField_Endpoint),
        .region = appGetRemoteField(remote, AppRemoteField_Region),
        .accessKeyId = appGetRemoteField(remote, AppRemoteField_AccessKeyId),
        .secret = appGetRemoteField(remote, AppRemoteField_Secret),
    };
    return connection;
}

// NOTE: Lists the selected remote from its root: its bucket, or the bucket list when it has none.
static void appOpenSelectedRemote(void)
{
    g_App.selectionAnchor = APP_NO_SELECTION_ANCHOR;
    if (!g_App.remoteCount)
    {
        fiClose(&g_App.fileIndex);
        return;
    }
    RemoteConnection connection = appGetSelectedConnection();
    remoteSetConnection(&g_App.remoteFileSource, &connection);
    fiOpenRoot(&g_App.fileIndex, appGetRemoteField(&g_App.remotes[g_App.selectedRemote], AppRemoteField_Bucket));
    UiScroll topScroll = {0};
    g_App.fileListScroll = topScroll;
}

// NOTE: Under a script the dialogs return the script's dialog answer instead of showing; none cancels.
static b32 appShowOpenFilesDialog(Str8** paths, u32* pathCount)
{
    if (g_App.isScript)
    {
        return srunTakeDialogPaths(&g_App.runner, &g_App.frame, paths, pathCount);
    }
    return sysShowOpenFilesDialog(&g_App.frame, paths, pathCount);
}

static b32 appShowSaveDialog(Str8 fileName, Str8* path)
{
    if (g_App.isScript)
    {
        Str8* paths = 0;
        u32 pathCount = 0;
        b32 isAnswered = srunTakeDialogPaths(&g_App.runner, &g_App.frame, &paths, &pathCount);
        *path = isAnswered ? paths[0] : *path;
        return isAnswered;
    }
    return sysShowSaveDialog(&g_App.frame, fileName, path);
}

static b32 appShowFolderDialog(Str8* path)
{
    if (g_App.isScript)
    {
        Str8* paths = 0;
        u32 pathCount = 0;
        b32 isAnswered = srunTakeDialogPaths(&g_App.runner, &g_App.frame, &paths, &pathCount);
        *path = isAnswered ? paths[0] : *path;
        return isAnswered;
    }
    return sysShowFolderDialog(&g_App.frame, path);
}

// NOTE: Room for a batch of count transfers on the pending stack; a batch the prompt still holds is dropped.
static b32 appBeginPendingTransfers(u32 count)
{
    mmStackRewind(&g_App.pendingStack, g_App.pendingStart);
    g_App.pendingTransferCount = 0;
    g_App.promptedTransferIndex = 0;
    g_App.shouldApplyToRemaining = 0;
    Str32 noPath = {0};
    g_App.pendingDirMarkerPath = noPath;
    g_App.pendingTransfers = mmStackPushAligned(&g_App.pendingStack, count * sizeof(AppPendingTransfer), _Alignof(AppPendingTransfer));
    return g_App.pendingTransfers != 0;
}

// NOTE: Copies the paths onto the pending stack. The caller made room for it with appBeginPendingTransfers.
static void appAddPendingTransfer(TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size, b32 doesTargetExist)
{
    AppPendingTransfer pending =
    {
        .direction = direction,
        .remotePath = appJoinText(&g_App.pendingStack, remotePath, Str32Lit("")),
        .localPath = appJoinText(&g_App.pendingStack, localPath, Str32Lit("")),
        .size = size,
        .doesTargetExist = doesTargetExist,
    };
    if (pending.remotePath.size == remotePath.size && pending.localPath.size == localPath.size)
    {
        g_App.pendingTransfers[g_App.pendingTransferCount] = pending;
        g_App.pendingTransferCount += 1;
    }
    else
    {
        g_App.transferError = Str32Lit("Couldn't queue every file.");
    }
}

// NOTE: Shows the overwrite prompt for the next existing target. When none is left, queues the batch, minus the
// skipped files, and the folder's ".dir" when a file goes.
static void appContinuePendingTransfers(void)
{
    while (g_App.promptedTransferIndex < g_App.pendingTransferCount)
    {
        if (g_App.pendingTransfers[g_App.promptedTransferIndex].doesTargetExist)
        {
            g_App.isOverwritePromptShown = 1;
            return;
        }
        g_App.promptedTransferIndex += 1;
    }
    g_App.isOverwritePromptShown = 0;
    b32 isAnyQueued = 0;
    for (u32 i = 0; i < g_App.pendingTransferCount; i += 1)
    {
        AppPendingTransfer* pending = &g_App.pendingTransfers[i];
        if (pending->isSkipped)
        {
            continue;
        }
        if (xferAdd(&g_App.transferQueue, pending->direction, pending->remotePath, pending->localPath, pending->size))
        {
            isAnyQueued = 1;
        }
        else
        {
            g_App.transferError = Str32Lit("Couldn't queue every file.");
        }
    }
    MemoryStack* frame = &g_App.frame;
    Str8 noBytes = {0};
    if (isAnyQueued && g_App.pendingDirMarkerPath.size)
    {
        if (!sysWriteFile(frame, g_App.dirMarkerPath, noBytes) ||
            !xferAdd(&g_App.transferQueue, TransferDirection_Upload, g_App.pendingDirMarkerPath,
                utf8ToStr32(frame, g_App.dirMarkerPath), 0))
        {
            g_App.transferError = Str32Lit("Couldn't queue the folder's .dir.");
        }
    }
    g_App.pendingTransferCount = 0;
}

// NOTE: One selected file goes where the save dialog says; several go into the folder the folder dialog picks.
static void appStartDownloads(void)
{
    FileIndex* index = &g_App.fileIndex;
    MemoryStack* frame = &g_App.frame;
    u32 selectedCount = 0;
    FileIndexEntry* firstSelected = 0;
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        if (index->entries[i].isSelected)
        {
            firstSelected = firstSelected ? firstSelected : &index->entries[i];
            selectedCount += 1;
        }
    }
    if (!selectedCount)
    {
        return;
    }
    Str8 chosenPath = {0};
    b32 isChosen = 0;
    if (selectedCount == 1)
    {
        Str32 name = appGetLastPathPart(fiGetEntryPath(index, firstSelected));
        isChosen = appShowSaveDialog(utf8FromStr32(frame, name), &chosenPath);
    }
    else
    {
        isChosen = appShowFolderDialog(&chosenPath);
    }
    Str32 chosen = utf8ToStr32(frame, chosenPath);
    if (!isChosen || !chosen.size || !appBeginPendingTransfers(selectedCount))
    {
        return;
    }
    // NOTE: A drive's root, "C:\\", already ends with a separator.
    Str32 folder = chosen.data[chosen.size - 1] == '\\' ? chosen : appJoinText(frame, chosen, Str32Lit("\\"));
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        FileIndexEntry* entry = &index->entries[i];
        if (!entry->isSelected)
        {
            continue;
        }
        MemoryStackMark mark = mmStackGetMark(frame);
        Str32 remotePath = fiGetEntryPath(index, entry);
        Str32 localPath = selectedCount == 1 ? chosen : appJoinText(frame, folder, appGetLastPathPart(remotePath));
        SysFileInfo localFile = sysGetFileInfo(frame, utf8FromStr32(frame, localPath));
        appAddPendingTransfer(TransferDirection_Download, remotePath, localPath, entry->size, localFile.doesExist);
        mmStackRewind(frame, mark);
    }
    appContinuePendingTransfers();
}

static b32 appHasFileNamed(Str32 name)
{
    FileIndex* index = &g_App.fileIndex;
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        FileIndexEntry* entry = &index->entries[i];
        if (!entry->isDir && str32Equals(appGetLastPathPart(fiGetEntryPath(index, entry)), name))
        {
            return 1;
        }
    }
    return 0;
}

// NOTE: The chosen files go into the open folder. A folder without its ".dir" gets one with them.
static void appStartUploads(void)
{
    FileIndex* index = &g_App.fileIndex;
    MemoryStack* frame = &g_App.frame;
    Str8* paths = 0;
    u32 pathCount = 0;
    if (!appShowOpenFilesDialog(&paths, &pathCount) || !appBeginPendingTransfers(pathCount))
    {
        return;
    }
    Str32 dirPrefix = appJoinText(frame, index->dirPath, Str32Lit("/"));
    if (!index->hasDirMarker)
    {
        g_App.pendingDirMarkerPath = appJoinText(&g_App.pendingStack, dirPrefix, Str32Lit(".dir"));
    }
    for (u32 i = 0; i < pathCount; i += 1)
    {
        MemoryStackMark mark = mmStackGetMark(frame);
        Str32 localPath = utf8ToStr32(frame, paths[i]);
        Str32 name = appGetLastLocalPathPart(localPath);
        SysFileInfo localFile = sysGetFileInfo(frame, paths[i]);
        appAddPendingTransfer(TransferDirection_Upload, appJoinText(frame, dirPrefix, name), localPath, localFile.size, appHasFileNamed(name));
        mmStackRewind(frame, mark);
    }
    appContinuePendingTransfers();
}

// NOTE: Where the file goes, as the user knows it: the local path, or the remote one.
static Str32 appGetTransferTarget(TransferDirection direction, Str32 remotePath, Str32 localPath)
{
    return direction == TransferDirection_Download ? localPath : appJoinText(&g_App.frame, Str32Lit("s3:"), remotePath);
}

static void appDrawOverwritePrompt(UiContext* ui)
{
    AppPendingTransfer* pending = &g_App.pendingTransfers[g_App.promptedTransferIndex];
    u32 remainingCount = 0;
    for (u32 i = g_App.promptedTransferIndex + 1; i < g_App.pendingTransferCount; i += 1)
    {
        remainingCount += g_App.pendingTransfers[i].doesTargetExist;
    }
    // NOTE: Room for the title, two lines of text, the buttons and the padding; the checkbox row adds one more.
    f32 promptHeight = 160.0f + (remainingCount ? APP_BUTTON_HEIGHT + UI_SPACING : 0.0f);
    uiBeginModal(ui, Str32Lit("File exists"), 520.0f, promptHeight);
    uiBeginScroll(ui, Str32Lit("Prompt"), &g_App.promptScroll, 0, 0, 12.0f);
    appDrawMessage(ui, Str32Lit("This file exists already:"), APP_TEXT_COLOR);
    appDrawMessage(ui, appGetTransferTarget(pending->direction, pending->remotePath, pending->localPath), APP_TEXT_COLOR);
    if (remainingCount)
    {
        char text[64];
        i32 length = stbsp_snprintf(text, sizeof(text), "%u more exist", remainingCount);
        uiBeginRow(ui);
        uiCheckbox(ui, Str32Lit("Apply to remaining"), &g_App.shouldApplyToRemaining, 180.0f);
        appDrawRowText(ui, appConvertAsciiToStr32(&g_App.frame, text, length), TextAlign_Left, 0, APP_BUTTON_HEIGHT, APP_TEXT_COLOR);
        uiEndRow(ui);
    }
    uiBeginRow(ui);
    b32 shouldOverwrite = uiButton(ui, Str32Lit("Overwrite"), 90.0f);
    b32 shouldSkip = uiButton(ui, Str32Lit("Skip"), 72.0f);
    b32 shouldCancelAll = uiButton(ui, Str32Lit("Cancel all"), 90.0f);
    uiEndRow(ui);
    uiEndScroll(ui);
    uiEndModal(ui);
    if (shouldOverwrite || shouldSkip)
    {
        u32 answeredEnd = remainingCount && g_App.shouldApplyToRemaining ? g_App.pendingTransferCount : g_App.promptedTransferIndex + 1;
        for (u32 i = g_App.promptedTransferIndex; i < answeredEnd; i += 1)
        {
            AppPendingTransfer* answered = &g_App.pendingTransfers[i];
            answered->isSkipped = answered->doesTargetExist && shouldSkip;
            answered->doesTargetExist = 0;
        }
        appContinuePendingTransfers();
    }
    else if (shouldCancelAll)
    {
        g_App.pendingTransferCount = 0;
        g_App.isOverwritePromptShown = 0;
    }
}

static Str32 appFormatTransferBytes(uptr bytesDone, uptr size)
{
    return appJoinText(&g_App.frame, appJoinText(&g_App.frame, appFormatSize(bytesDone), Str32Lit(" of ")), appFormatSize(size));
}

static f32 appGetTransferFraction(uptr bytesDone, uptr size)
{
    return size ? (f32)((f64)bytesDone / (f64)size) : 1.0f;
}

// NOTE: Always at the bottom: what runs and waits, the bytes of every listed transfer, and the Transfers button.
static void appDrawTransfersBar(UiContext* ui)
{
    TransferQueue* queue = &g_App.transferQueue;
    Str32 warning = appGetHistoryWarning();
    if (warning.size)
    {
        uiBeginRow(ui);
        appDrawRowText(ui, warning, TextAlign_Left, 0, APP_ROW_HEIGHT, APP_ERROR_COLOR);
        uiEndRow(ui);
    }

    uptr bytesDone = 0;
    uptr size = 0;
    xferGetBytes(queue, &bytesDone, &size);
    char text[64];
    i32 length = stbsp_snprintf(text, sizeof(text), "%u running, %u queued", queue->runningCount, queue->pending.entryCount);
    uiBeginRow(ui);
    appDrawRowText(ui, appConvertAsciiToStr32(&g_App.frame, text, length), TextAlign_Left, 150.0f, APP_BUTTON_HEIGHT, APP_TEXT_COLOR);
    appDrawRowText(ui, appFormatTransferBytes(bytesDone, size), TextAlign_Left, 150.0f, APP_BUTTON_HEIGHT, APP_TEXT_COLOR);
    uiProgressBar(ui, Str32Lit("Total progress"), appGetTransferFraction(bytesDone, size), 200.0f);
    // NOTE: Not "Transfers": that is the window's id.
    if (uiButton(ui, Str32Lit("Transfers..."), 100.0f))
    {
        g_App.transferTab = 0;
        g_App.areTransfersShown = 1;
    }
    if (g_App.transferError.size)
    {
        appDrawRowText(ui, g_App.transferError, TextAlign_Left, 0, APP_BUTTON_HEIGHT, APP_ERROR_COLOR);
    }
    uiEndRow(ui);
}

static void appDrawTransfers(UiContext* ui)
{
    const Str32 stateNames[TransferState_Count] =
    {
        [TransferState_Queued] = Str32Lit("queued"),
        [TransferState_Running] = Str32Lit("running"),
        [TransferState_Done] = Str32Lit("done"),
        [TransferState_Failed] = Str32Lit("failed"),
        [TransferState_Canceled] = Str32Lit("canceled"),
    };
    TransferQueue* queue = &g_App.transferQueue;
    uiBeginModal(ui, Str32Lit("Transfers"), 860.0f, 480.0f);
    const Str32 tabs[] = {Str32Lit("Pending"), Str32Lit("Done"), Str32Lit("Failed")};
    uiTabs(ui, tabs, ArrayCount(tabs), &g_App.transferTab);
    TransferHistory* histories[] = {0, &queue->done, &queue->failed};
    TransferHistory* history = histories[g_App.transferTab];

    // NOTE: Inside the padding the body scroll has no height limit to measure: take the panel's.
    f32 footerHeight = APP_BUTTON_HEIGHT + UI_SPACING;
    f32 listHeight = fMax(uiGetRemainingLayoutHeight(ui) - 2.0f * 12.0f - footerHeight, APP_BUTTON_HEIGHT);
    uiBeginScroll(ui, Str32Lit("Transfers body"), &g_App.transfersBodyScroll, 0, 0, 12.0f);
    uiBeginScroll(ui, Str32Lit("Transfer list"), &g_App.transferListScroll[g_App.transferTab], 0, listHeight, 0.0f);
    u32 rowCount = history ? history->entryCount : xferGetRowCount(queue);
    if (!rowCount)
    {
        appDrawMessage(ui, Str32Lit("No transfers."), APP_TEXT_COLOR);
    }
    // NOTE: The queue can't change while its rows are walked: a pressed button acts after the loop.
    TransferRow canceledRow = {0};
    b32 isCancelPressed = 0;
    UiList list = uiBeginList(ui, rowCount, APP_BUTTON_HEIGHT);
    TransferRowIterator rows = {0};
    if (!history)
    {
        rows = xferBeginRows(queue, list.first);
    }
    TransferRow row;
    for (u32 i = list.first; i < list.end; i += 1)
    {
        if (history)
        {
            row = xferGetHistoryRow(history, i);
        }
        else if (!xferNextRow(&rows, &row))
        {
            break;
        }

        TransferRow* transfer = &row;
        b32 isDownload = transfer->direction == TransferDirection_Download;
        b32 hasFailed = transfer->state == TransferState_Failed;
        // NOTE: A row index would move to another transfer as transfers finish, between press and release.
        uiPushIndex(ui, row.transferId);
        uiBeginRow(ui);
        appDrawCell(ui, 0, isDownload ? Str32Lit("Down") : Str32Lit("Up"), TextAlign_Left, 40.0f, APP_BUTTON_HEIGHT);
        appDrawCell(ui, 1, appGetLastPathPart(transfer->remotePath), TextAlign_Left, 150.0f, APP_BUTTON_HEIGHT);
        f32 detailWidth = fMax(uiGetRemainingLayoutWidth(ui) - 370.0f - 5.0f * UI_SPACING, 1.0f);
        Str32 detail = hasFailed ? transfer->error : appGetTransferTarget(transfer->direction, transfer->remotePath, transfer->localPath);
        uiPushIndex(ui, 2);
        appDrawRowText(ui, detail, TextAlign_Left, detailWidth, APP_BUTTON_HEIGHT, hasFailed ? APP_ERROR_COLOR : APP_TEXT_COLOR);
        uiPopId(ui);
        uiProgressBar(ui, Str32Lit("Progress"), appGetTransferFraction(transfer->bytesDone, transfer->size), 100.0f);
        appDrawCell(ui, 3, appFormatTransferBytes(transfer->bytesDone, transfer->size), TextAlign_Right, 140.0f, APP_BUTTON_HEIGHT);
        appDrawCell(ui, 4, stateNames[transfer->state], TextAlign_Left, 70.0f, APP_BUTTON_HEIGHT);
        if (transfer->state == TransferState_Queued || transfer->state == TransferState_Running)
        {
            if (uiButton(ui, Str32Lit("Cancel"), 60.0f))
            {
                canceledRow = row;
                isCancelPressed = 1;
            }
        }
        uiEndRow(ui);
        uiPopId(ui);
    }
    uiEndList(ui, list);
    if (isCancelPressed)
    {
        xferCancel(queue, &canceledRow);
    }
    uiEndScroll(ui);
    uiBeginRow(ui);
    if (uiButton(ui, Str32Lit("Clear"), 120.0f))
    {
        xferClearFinished(queue);
        Str32 noError = {0};
        g_App.transferError = noError;
    }
    if (uiButton(ui, Str32Lit("Cancel all"), 90.0f))
    {
        xferCancelAll(queue);
    }
    if (uiButton(ui, Str32Lit("Close"), 72.0f))
    {
        g_App.areTransfersShown = 0;
    }
    uiEndRow(ui);
    uiEndScroll(ui);
    uiEndModal(ui);
}

static void appOpenRemoteSetup(u32 index)
{
    AppRemote empty = {0};
    UiScroll topScroll = {0};
    Str32 noError = {0};
    g_App.editedRemote = index;
    g_App.remoteDraft = index < g_App.remoteCount ? g_App.remotes[index] : empty;
    g_App.remoteFormScroll = topScroll;
    g_App.isRemoteSetupShown = 1;
    g_App.isSecretShown = 0;
    g_App.remoteError = noError;
}

static void appSaveRemoteDraft(void)
{
    AppRemote* draft = &g_App.remoteDraft;
    if (!appHasFieldText(appGetRemoteField(draft, AppRemoteField_Endpoint)))
    {
        g_App.remoteError = Str32Lit("Endpoint is required.");
        return;
    }
    Str32 name = appGetRemoteField(draft, AppRemoteField_Name);
    if (!appHasFieldText(name))
    {
        // NOTE: At most remoteCount of these names can already be in use.
        for (u32 suffix = 1; suffix <= g_App.remoteCount + 1; suffix += 1)
        {
            char nameBuffer[32];
            i32 nameLength = stbsp_snprintf(nameBuffer, sizeof(nameBuffer), "Remote %u", suffix);
            name = appConvertAsciiToStr32(&g_App.frame, nameBuffer, nameLength);
            if (name.size && appFindRemote(name) == g_App.remoteCount)
            {
                memcpy(draft->fields[AppRemoteField_Name], name.data, name.size * sizeof(u32));
                draft->lengths[AppRemoteField_Name] = name.size;
                break;
            }
        }
        name = appGetRemoteField(draft, AppRemoteField_Name);
    }
    if (!appIsValidRemoteName(name))
    {
        g_App.remoteError = Str32Lit("Use a name without brackets.");
        return;
    }
    u32 index = g_App.editedRemote;
    u32 existingIndex = appFindRemote(name);
    if (existingIndex < g_App.remoteCount && existingIndex != index)
    {
        g_App.remoteError = Str32Lit("That remote name is already in use.");
        return;
    }
    if (!appWriteRemotes(index, draft))
    {
        g_App.remoteError = Str32Lit("Couldn't save remotes.ini.");
        return;
    }
    g_App.remotes[index] = *draft;
    if (index == g_App.remoteCount)
    {
        g_App.remoteCount += 1;
    }
    g_App.selectedRemote = index;
    g_App.isRemoteSetupShown = 0;
    Str32 noError = {0};
    g_App.remoteError = appWriteSelectedRemote(index) ? noError : Str32Lit("Couldn't save app.ini.");
    appOpenSelectedRemote();
}

static void appDeleteEditedRemote(void)
{
    u32 index = g_App.editedRemote;
    if (!appWriteRemotes(index, 0))
    {
        g_App.remoteError = Str32Lit("Couldn't save remotes.ini.");
        return;
    }

    g_App.remoteCount -= 1;
    if (index < g_App.remoteCount)
    {
        memmove(&g_App.remotes[index], &g_App.remotes[index + 1],
            (g_App.remoteCount - index) * sizeof(AppRemote));
    }
    g_App.selectedRemote = 0;
    g_App.isRemoteSetupShown = 0;
    Str32 noError = {0};
    g_App.remoteError = appWriteSelectedRemote(0) ? noError : Str32Lit("Couldn't save app.ini.");
    appOpenSelectedRemote();
}

static void appDrawRemoteSetup(UiContext* ui)
{
    const Str32 labels[AppRemoteField_Count] =
    {
        Str32Lit("Name"), Str32Lit("Endpoint"), Str32Lit("Region"), Str32Lit("Access key ID"),
        Str32Lit("Secret"), Str32Lit("Bucket"),
    };
    uiBeginModal(ui, Str32Lit("Remote setup"), 500.0f, 344.0f);
    uiBeginScroll(ui, Str32Lit("Remote fields"), &g_App.remoteFormScroll, 0, 0, 12.0f);
    for (u32 field = 0; field < AppRemoteField_Count; field += 1)
    {
        b32 isSecret = field == AppRemoteField_Secret;
        UiTextBuffer buffer =
        {
            .data = g_App.remoteDraft.fields[field],
            .size = g_App.remoteDraft.lengths[field],
            .capacity = field == AppRemoteField_Name ? APP_REMOTE_NAME_CAPACITY : APP_REMOTE_FIELD_CAPACITY,
        };
        uiBeginRow(ui);
        Str32 caption = appJoinText(&g_App.frame, labels[field], Str32Lit(":"));
        appDrawRowText(ui, caption, TextAlign_Left, 106.0f, APP_ROW_HEIGHT, APP_TEXT_COLOR);
        f32 fieldWidth = isSecret ? fMax(uiGetRemainingLayoutWidth(ui) - 74.0f, 1.0f) : 0.0f;
        u32 flags = isSecret && !g_App.isSecretShown ? UiTextFlag_Password : 0;
        uiTextField(ui, labels[field], &buffer, flags, fieldWidth, 0);
        g_App.remoteDraft.lengths[field] = buffer.size;
        if (isSecret && uiButton(ui, g_App.isSecretShown ? Str32Lit("Hide") : Str32Lit("Show"), 0))
        {
            g_App.isSecretShown = !g_App.isSecretShown;
        }
        uiEndRow(ui);
    }

    uiBeginRow(ui);
    uiDisabledButton(ui, Str32Lit("Test connection"), 130.0f);
    if (uiButton(ui, Str32Lit("Cancel"), 72.0f))
    {
        g_App.isRemoteSetupShown = 0;
        Str32 noError = {0};
        g_App.remoteError = noError;
    }
    b32 isEditing = g_App.editedRemote < g_App.remoteCount;
    if (uiButton(ui, Str32Lit("Save"), 72.0f))
    {
        appSaveRemoteDraft();
    }
    if (isEditing && uiButton(ui, Str32Lit("Delete remote"), 108.0f))
    {
        appDeleteEditedRemote();
    }
    uiEndRow(ui);
    if (g_App.isRemoteSetupShown && g_App.remoteError.size)
    {
        appDrawMessage(ui, g_App.remoteError, APP_ERROR_COLOR);
    }
    uiEndScroll(ui);
    uiEndModal(ui);
}

static void appDrawRemotePicker(UiContext* ui)
{
    UiItem items[APP_MAX_REMOTES] = {0};
    b32 areTransfersActive = appAreTransfersActive();
    uiBeginRow(ui);
    if (g_App.remoteCount && areTransfersActive)
    {
        // NOTE: Its own id scope: a remote may be named like a button beside it.
        uiPushIndex(ui, 0);
        uiDisabledButton(ui, appGetRemoteField(&g_App.remotes[g_App.selectedRemote], AppRemoteField_Name), 180.0f);
        uiPopId(ui);
    }
    else if (g_App.remoteCount)
    {
        for (u32 index = 0; index < g_App.remoteCount; index += 1)
        {
            items[index].label = appGetRemoteField(&g_App.remotes[index], AppRemoteField_Name);
        }
        u32 selection = g_App.selectedRemote;
        if (uiDropdown(ui, Str32Lit("Remote"), items, g_App.remoteCount, &selection, 180.0f))
        {
            if (appWriteSelectedRemote(selection))
            {
                g_App.selectedRemote = selection;
                Str32 noError = {0};
                g_App.remoteError = noError;
                appOpenSelectedRemote();
            }
            else
            {
                g_App.remoteError = Str32Lit("Couldn't save app.ini.");
            }
        }
    }
    else
    {
        uiDisabledButton(ui, Str32Lit("No remotes"), 180.0f);
    }
    if (g_App.remoteCount == APP_MAX_REMOTES || areTransfersActive)
    {
        uiDisabledButton(ui, Str32Lit("Add remote"), APP_WIDE_BUTTON_WIDTH);
    }
    else if (uiButton(ui, Str32Lit("Add remote"), APP_WIDE_BUTTON_WIDTH))
    {
        appOpenRemoteSetup(g_App.remoteCount);
    }
    if (g_App.remoteCount && areTransfersActive)
    {
        uiDisabledButton(ui, Str32Lit("Edit remote"), APP_WIDE_BUTTON_WIDTH);
    }
    else if (g_App.remoteCount && uiButton(ui, Str32Lit("Edit remote"), APP_WIDE_BUTTON_WIDTH))
    {
        appOpenRemoteSetup(g_App.selectedRemote);
    }
    uiEndRow(ui);
    if (!g_App.isRemoteSetupShown && g_App.remoteError.size)
    {
        appDrawMessage(ui, g_App.remoteError, APP_ERROR_COLOR);
    }
}

// NOTE: A missing or broken icon keeps texture 0 with a size, and the UI draws a placeholder square for it.
// name is a string literal (Str8Lit): the texture keeps it as its debug name.
static UiIcon appLoadIcon(Str8 exeDirectory, Str8 name)
{
    UiIcon icon =
    {
        .width = (u32)APP_ICON_SIZE,
        .height = (u32)APP_ICON_SIZE,
    };
    MemoryStackMark mark = mmStackGetMark(&g_App.frame);
    Str8 path = str8Concat(&g_App.frame, str8Concat(&g_App.frame, exeDirectory, Str8Lit("assets/icons/")), name);
    Image image = {0};
    if (path.data && imgLoadPng(&g_App.permanent, &g_App.frame, path, &image))
    {
        icon.texture = rCreateTexture((const char*)name.data, image.pixels, image.width, image.height, RenderFormat_Rgba8);
        icon.width = image.width;
        icon.height = image.height;
    }
    mmStackRewind(&g_App.frame, mark);
    return icon;
}

b32 appInit(const SysInfo* systemInfo, Str8 exeDirectory, Str8* args, u32 argCount, b32 isOverlayScript)
{
    // NOTE: Address space only; pages are committed as the stacks grow and blocks are allocated.
    g_App.permanent = mmStackReserve(Gigabytes(1));
    g_App.frame = mmStackReserve(Gigabytes(1));
    g_App.secondFrame = mmStackReserve(Gigabytes(1));
    g_App.blocks = mmCreateBlockAllocator(Kilobytes(64), Gigabytes(128), systemInfo->pageSize);
    if (!g_App.permanent.memory || !g_App.frame.memory || !g_App.secondFrame.memory || !g_App.blocks.base)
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
    if (fontPath.data)
    {
        SysReadFileResult fontFile = sysReadFile(&g_App.permanent, fontPath);
        if (fontFile.wasRead)
        {
            g_App.font = txtAddFont(g_App.text, fontFile.data, &g_App.permanent, &g_App.frame);
        }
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
    srunStart(&g_App.runner, &g_App.permanent, &g_App.frame, exeDirectory, args, argCount);
    (void)systemInfo; // NOTE: Unused for now.
    MemoryStack remoteStack = mmStackReserve(Megabytes(64));
    if (!remoteStack.memory)
    {
        return 0;
    }
    g_App.isScript = g_App.runner.isScriptRequested || isOverlayScript;
    Str8 remotesName = g_App.isScript ? Str8Lit("remotes-test.ini") : Str8Lit("remotes.ini");
    Str8 settingsName = g_App.isScript ? Str8Lit("app-test.ini") : Str8Lit("app.ini");
    g_App.remotesPath = str8Concat(&g_App.permanent, exeDirectory, remotesName);
    g_App.appSettingsPath = str8Concat(&g_App.permanent, exeDirectory, settingsName);
    if (!g_App.remotesPath.data || !g_App.appSettingsPath.data)
    {
        return 0;
    }
    appLoadRemoteSettings();
    g_App.folderIcon = appLoadIcon(exeDirectory, Str8Lit("folder.png"));
    g_App.fileIcon = appLoadIcon(exeDirectory, Str8Lit("file.png"));
    g_App.pendingStack = mmStackReserve(Megabytes(64));
    g_App.dirMarkerPath = str8Concat(&g_App.permanent, exeDirectory, Str8Lit("dir-marker"));
    if (!g_App.pendingStack.memory || !g_App.dirMarkerPath.data)
    {
        return 0;
    }
    g_App.pendingStart = mmStackGetMarkNamed(&g_App.pendingStack, "pending transfers");
    Scratch scratch =
    {
        .first = &g_App.frame,
        .second = &g_App.secondFrame,
    };
    Str8 doneName = g_App.isScript ? Str8Lit("done-test.jsonl") : Str8Lit("done.jsonl");
    Str8 failedName = g_App.isScript ? Str8Lit("failed-test.jsonl") : Str8Lit("failed.jsonl");
    Str8 donePath = str8Concat(&g_App.permanent, exeDirectory, doneName);
    Str8 failedPath = str8Concat(&g_App.permanent, exeDirectory, failedName);
    if (!donePath.data || !failedPath.data ||
        !xferCreate(&g_App.transferQueue, &g_App.blocks, scratch, &g_App.permanent, donePath, failedPath))
    {
        return 0;
    }
    remoteCreate(&g_App.remoteFileSource, remoteStack, &g_App.frame);
    fiCreate(&g_App.fileIndex, &g_App.remoteFileSource);
    appOpenSelectedRemote();
    return 1;
}

b32 appIsModalOpen(void)
{
    return g_App.isRemoteSetupShown || g_App.isOverwritePromptShown || g_App.areTransfersShown;
}

b32 appUpdate(SysInput* input, f32 dt)
{
    (void)dt;
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 scriptRunning = srunBeginUpdate(&g_App.runner, g_App.ui, &frameInput);

    b32 isLoading = fiUpdate(&g_App.fileIndex);

    MemoryStackMark frameStart = mmStackGetMarkNamed(&g_App.frame, "file list");
    MemoryStackMark secondFrameStart = mmStackGetMarkNamed(&g_App.secondFrame, "update");
    // NOTE: The remote can't change while a transfer is pending or running (appAreTransfersActive).
    RemoteConnection connection = {0};
    if (g_App.remoteCount)
    {
        connection = appGetSelectedConnection();
    }
    TransferUpdateResult transferResult = xferUpdate(&g_App.transferQueue, &connection, sysGetSeconds());
    // NOTE: The folder the uploads went into shows them; a listing of another folder is left alone.
    if (transferResult.didUploadsFinish && g_App.fileIndex.dirPath.size && !isLoading)
    {
        fiOpenDir(&g_App.fileIndex, g_App.fileIndex.dirPath);
        g_App.selectionAnchor = APP_NO_SELECTION_ANCHOR;
        isLoading = 1;
    }
    if (!g_App.isScript && uiWantsPaste(g_App.ui, &frameInput))
    {
        Str8 clipboard = {0};
        if (sysGetClipboardText(&g_App.frame, &clipboard))
        {
            Str32 text = utf8ToStr32(&g_App.frame, clipboard);
            if (!clipboard.size || text.data)
            {
                uiSetClipboard(g_App.ui, text);
            }
        }
    }
    b32 wasRemoteSetupShown = g_App.isRemoteSetupShown;
    b32 wasOverwritePromptShown = g_App.isOverwritePromptShown;
    b32 wereTransfersShown = g_App.areTransfersShown;
    if (appIsModalOpen())
    {
        uiBeginModalFrame(g_App.ui, &frameInput, &g_App.list);
    }
    else
    {
        uiBegin(g_App.ui, &frameInput, &g_App.list);
    }
    appDrawRemotePicker(g_App.ui);
    Str32 targetDirPath = {0};
    b32 shouldNavigate = 0;
    b32 shouldEditRemote = 0;
    b32 shouldUpload = 0;
    b32 shouldDownload = 0;
    if (g_App.remoteCount)
    {
        appDrawFileList(g_App.ui, &frameInput, &targetDirPath, &shouldNavigate, &shouldEditRemote, &shouldUpload, &shouldDownload);
    }
    appDrawTransfersBar(g_App.ui);
    if (wasRemoteSetupShown)
    {
        appDrawRemoteSetup(g_App.ui);
    }
    else if (wasOverwritePromptShown)
    {
        appDrawOverwritePrompt(g_App.ui);
    }
    else if (wereTransfersShown)
    {
        appDrawTransfers(g_App.ui);
    }
    b32 uiChanged = uiEnd(g_App.ui);
    Str32 copied = uiGetCopiedText(g_App.ui);
    if (!g_App.isScript && copied.size)
    {
        sysSetClipboardText(utf8FromStr32(&g_App.frame, copied));
    }

    if (shouldNavigate)
    {
        fiOpenDir(&g_App.fileIndex, targetDirPath);
        g_App.selectionAnchor = APP_NO_SELECTION_ANCHOR;
        UiScroll topScroll = {0};
        g_App.fileListScroll = topScroll;
    }
    // NOTE: After uiEnd: a native dialog blocks this update until it closes.
    if (shouldUpload)
    {
        appStartUploads();
    }
    if (shouldDownload)
    {
        appStartDownloads();
    }
    if (shouldEditRemote)
    {
        appOpenRemoteSetup(g_App.selectedRemote);
    }

    srunEndUpdate(&g_App.runner, &g_App.frame);
    sysRecordAppStats(&g_App.permanent, &g_App.frame, g_App.ui, &g_App.list);
    mmStackRewind(&g_App.frame, frameStart);
    mmStackRewind(&g_App.secondFrame, secondFrameStart);
    return uiChanged || scriptRunning || shouldNavigate || shouldEditRemote || isLoading || shouldUpload || shouldDownload ||
        transferResult.isActive;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    srunEndRender(&g_App.runner, &g_App.frame);
}

#undef MM_SCOPE_NAME
