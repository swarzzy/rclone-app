#define MM_SCOPE_NAME "App"

#include "App.h"
#include "AppUi.h"
#include "FileDelete.h"
#include "FileIndex.h"
#include "Ini.h"
#include "Platform.h"
#include "Ui.h"
#include "ScriptRunner.h"
#include "Strings.h"
#include "TransferUi.h"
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

// NOTE: The real app browses the selected remote through the file index. Transfers live in TransferUi.c. The UI
// framework's test screen lives in Playground.c.

#define APP_ROW_HEIGHT 20.0f
#define APP_ICON_SIZE 20.0f
#define APP_FOLDER_COLOR DrawColor(240, 195, 80, 255)
#define APP_FILE_COLOR DrawColor(225, 228, 235, 255)
#define APP_MODIFIED_WIDTH 150.0f
#define APP_TYPE_WIDTH 120.0f
#define APP_BUTTON_WIDTH 80.0f
#define APP_WIDE_BUTTON_WIDTH 100.0f
#define APP_UPLOAD_BUTTON_WIDTH 90.0f
#define APP_UPLOAD_FOLDER_BUTTON_WIDTH 130.0f
#define APP_FILE_LIST_PADDING 6.0f
#define APP_REMOTE_PICKER_WIDTH 180.0f
#define APP_NO_SELECTION_ANCHOR 0xffffffffu

#define APP_REMOTE_SETUP_WIDTH 500.0f
#define APP_REMOTE_SETUP_HEIGHT 344.0f
#define APP_REMOTE_SETUP_PADDING 12.0f
#define APP_REMOTE_CAPTION_WIDTH 106.0f
#define APP_SHOW_SECRET_WIDTH 74.0f // NOTE: What the secret's field leaves for the Show button.
#define APP_TEST_CONNECTION_WIDTH 130.0f
#define APP_CLOSE_SETUP_WIDTH 72.0f // NOTE: Cancel and Save.
#define APP_DELETE_REMOTE_WIDTH 108.0f

#define APP_DELETE_WINDOW_WIDTH 520.0f
#define APP_DELETE_WINDOW_HEIGHT 210.0f // NOTE: Room for the title, five lines of text, the buttons and the padding.
#define APP_DELETE_SHOWN_NAME_COUNT 3

#define APP_MAX_REMOTES 16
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

// NOTE: Bytes. Room for what DPAPI adds to a value; a value that still doesn't fit fails the save.
#define APP_PROTECTION_OVERHEAD 512

typedef struct AppState
{
    // NOTE: permanent lives as long as the app. frame and secondFrame are rewound after every update.
    MemoryStack permanent;
    MemoryStack transferBatch; // NOTE: The files picked for a transfer, until they are queued or canceled.
    MemoryStack frame;
    MemoryStack secondFrame; // NOTE: For results that must outlive a rewind of frame, such as the backend's error text.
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
    u32 selectionAnchor; // NOTE: The entry Shift+click selects from, or APP_NO_SELECTION_ANCHOR.

    TransferUi* transferUi;

    FileDelete fileDelete;
    b32 isDeleteConfirmationShown;
    b32 shouldListAgain; // NOTE: Uploads finished: waits while the list is what is being deleted.
    UiScroll deleteWindowScroll; // NOTE: Pads the delete window; scrolls only when a very long path doesn't fit.
} AppState;

static AppState g_App;

// NOTE: UTC, "YYYY-MM-DD HH:MM". The date is Howard Hinnant's days_from_civil inverse: years start on March 1, so the
// leap day ends a year.
static Str32 appFormatModifiedTime(i64 unixTime)
{
    static const i64 SECONDS_PER_DAY = 86400;
    static const i64 SECONDS_PER_HOUR = 3600;
    static const i64 SECONDS_PER_MINUTE = 60;
    static const i64 YEARS_PER_ERA = 400; // NOTE: The Gregorian calendar repeats every 400 years.
    static const i64 DAYS_PER_ERA = 146097;
    static const i64 DAYS_FROM_ERA_START_TO_1970 = 719468; // NOTE: From 0000-03-01 to 1970-01-01.
    i64 daysSinceEpoch = unixTime / SECONDS_PER_DAY;
    i64 secondOfDay = unixTime % SECONDS_PER_DAY;
    if (secondOfDay < 0)
    {
        secondOfDay += SECONDS_PER_DAY;
        daysSinceEpoch -= 1;
    }

    i64 daysSinceYear0March = daysSinceEpoch + DAYS_FROM_ERA_START_TO_1970;
    i64 era = (daysSinceYear0March >= 0 ? daysSinceYear0March : daysSinceYear0March - (DAYS_PER_ERA - 1)) / DAYS_PER_ERA;
    i64 dayOfEra = daysSinceYear0March - era * DAYS_PER_ERA;
    i64 yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    i64 dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    i64 monthSinceMarch = (5 * dayOfYear + 2) / 153;
    i64 day = dayOfYear - (153 * monthSinceMarch + 2) / 5 + 1;
    i64 month = monthSinceMarch < 10 ? monthSinceMarch + 3 : monthSinceMarch - 9;
    i64 year = yearOfEra + era * YEARS_PER_ERA + (month <= 2);

    i64 hour = secondOfDay / SECONDS_PER_HOUR;
    i64 minute = secondOfDay % SECONDS_PER_HOUR / SECONDS_PER_MINUTE;
    char text[32];
    i32 length = stbsp_snprintf(text, sizeof(text), "%04lld-%02lld-%02lld %02lld:%02lld", (long long)year, (long long)month,
        (long long)day, (long long)hour, (long long)minute);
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

    Str32 type = str32Concat(&g_App.frame, extension, Str32Lit(" File"));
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
    return str32Concat(&g_App.frame, label, index->isSortDescending ? Str32Lit(" v") : Str32Lit(" ^"));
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
    Str32 nameLabel = appGetSortLabel(Str32Lit("Name"), FileIndexSortKey_Name);
    f32 nameWidth = appGetNameWidth(ui);
    b32 isNameClicked = uiButton(ui, nameLabel, nameWidth);
    if (isNameClicked)
    {
        clickedSortKey = FileIndexSortKey_Name;
    }

    Str32 modifiedLabel = appGetSortLabel(Str32Lit("Date modified"), FileIndexSortKey_Modified);
    b32 isModifiedClicked = uiButton(ui, modifiedLabel, APP_MODIFIED_WIDTH);
    if (isModifiedClicked)
    {
        clickedSortKey = FileIndexSortKey_Modified;
    }

    // NOTE: Drawn as a header cell, but there is no sort by type.
    uiDisabledButton(ui, Str32Lit("Type"), APP_TYPE_WIDTH);

    Str32 sizeLabel = appGetSortLabel(Str32Lit("Size"), FileIndexSortKey_Size);
    b32 isSizeClicked = uiButton(ui, sizeLabel, APP_SIZE_WIDTH);
    if (isSizeClicked)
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

// NOTE: Explorer-style: a click selects the file alone, Ctrl+click adds or removes a file or folder, Shift+click selects
// everything from the last clicked one.
static void appSelectEntry(const SysInput* input, u32 clickedIndex)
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
        entry->isSelected = i >= rangeFirst && i <= rangeLast;
    }
}

static void appDrawFileRows(UiContext* ui, const SysInput* input, Str32* targetDirPath, b32* shouldNavigate)
{
    FileIndex* index = &g_App.fileIndex;
    u32 parentRowCount = index->dirPath.size > index->rootPathLength;
    u32 rowCount = index->entryCount + parentRowCount;
    UiList list = uiBeginList(ui, rowCount, APP_ROW_HEIGHT);
    b32 isCtrlDown = sysGetKeyDown(input, Key_Ctrl);
    b32 isShiftDown = sysGetKeyDown(input, Key_Shift);
    b32 isSelecting = isCtrlDown || isShiftDown;
    for (u32 i = list.first; i < list.end; i += 1)
    {
        // NOTE: Rows are "..", then the entries: directories first.
        b32 isParentRow = i < parentRowCount;
        FileIndexEntry* entry = isParentRow ? 0 : &index->entries[i - parentRowCount];
        Str32 entryPath = entry ? fiGetEntryPath(index, entry) : Str32Lit("");
        Str32 name = entry ? appGetLastPathPart(entryPath) : Str32Lit("..");

        uiPushIndex(ui, i);
        b32 isClicked = uiBeginItem(ui, name, APP_ROW_HEIGHT, entry && entry->isSelected);
        if (isClicked)
        {
            if (isParentRow)
            {
                *targetDirPath = str32GetParentPath(index->dirPath);
                *shouldNavigate = 1;
            }
            else if (entry->isDir && !isSelecting)
            {
                *targetDirPath = entryPath;
                *shouldNavigate = 1;
            }
            else
            {
                appSelectEntry(input, i - parentRowCount);
            }
        }

        b32 isFile = entry && !entry->isDir;
        UiIcon icon =
        {
            .sprite = isFile ? UiSprite_File : UiSprite_Folder,
            .size = APP_ICON_SIZE,
            .color = isFile ? APP_FILE_COLOR : APP_FOLDER_COLOR,
        };
        uiIcon(ui, Str32Lit("Icon"), icon);

        f32 nameWidth = fMax(appGetNameWidth(ui), 1.0f);
        appDrawCell(ui, g_App.font, 0, name, TextAlign_Left, nameWidth, APP_ROW_HEIGHT);

        Str32 modifiedTimeText = isFile ? appFormatModifiedTime(entry->modifiedTimeSeconds) : Str32Lit("");
        appDrawCell(ui, g_App.font, 1, modifiedTimeText, TextAlign_Left, APP_MODIFIED_WIDTH, APP_ROW_HEIGHT);

        Str32 type = Str32Lit("");
        if (entry)
        {
            type = isFile ? appGetFileType(name) : Str32Lit("File folder");
        }
        appDrawCell(ui, g_App.font, 2, type, TextAlign_Left, APP_TYPE_WIDTH, APP_ROW_HEIGHT);

        Str32 sizeText = isFile ? appFormatSize(&g_App.frame, entry->size) : Str32Lit("");
        appDrawCell(ui, g_App.font, 3, sizeText, TextAlign_Right, APP_SIZE_WIDTH, APP_ROW_HEIGHT);

        uiEndItem(ui);
        uiPopId(ui);
    }
    uiEndList(ui, list);
}

// NOTE: Uploads go into a loaded bucket folder: its listing says which names exist already, so not one cut at the index's cap.
static b32 appCanUpload(void)
{
    const FileIndex* index = &g_App.fileIndex;
    return index->dirPath.size && !index->isLoading && !index->error.size && index->entryCount == index->dirEntryCount;
}

// NOTE: Explorer-style: the path, column headers, the rows, and a status line at the bottom. A failed listing shows
// its error in place of the rows; ".." still works, as it does while a listing loads.
static void appDrawFileList(UiContext* ui, const SysInput* input, Str32* targetDirPath, b32* shouldNavigate, b32* shouldEditRemote,
    b32* shouldUpload, b32* shouldUploadFolder, b32* shouldDownload)
{
    FileIndex* index = &g_App.fileIndex;
    u32 selectedCount = 0;
    uptr selectedSize = 0;
    b32 isFolderSelected = 0;
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        selectedCount += index->entries[i].isSelected;
        selectedSize += index->entries[i].isSelected ? index->entries[i].size : 0;
        isFolderSelected |= index->entries[i].isSelected && index->entries[i].isDir;
    }

    uiBeginRow(ui);
    b32 isRefreshClicked = uiButton(ui, Str32Lit("Refresh"), APP_BUTTON_WIDTH);
    if (isRefreshClicked)
    {
        *targetDirPath = index->dirPath;
        *shouldNavigate = 1;
    }

    b32 canUpload = appCanUpload();
    if (canUpload)
    {
        *shouldUpload = uiButton(ui, Str32Lit("Upload..."), APP_UPLOAD_BUTTON_WIDTH);
        *shouldUploadFolder = uiButton(ui, Str32Lit("Upload folder..."), APP_UPLOAD_FOLDER_BUTTON_WIDTH);
    }
    else
    {
        uiDisabledButton(ui, Str32Lit("Upload..."), APP_UPLOAD_BUTTON_WIDTH);
        uiDisabledButton(ui, Str32Lit("Upload folder..."), APP_UPLOAD_FOLDER_BUTTON_WIDTH);
    }

    if (selectedCount)
    {
        *shouldDownload = uiButton(ui, Str32Lit("Download..."), APP_WIDE_BUTTON_WIDTH);
    }
    else
    {
        uiDisabledButton(ui, Str32Lit("Download..."), APP_WIDE_BUTTON_WIDTH);
    }

    // NOTE: The bucket list has an empty path: the app never deletes a bucket.
    if (selectedCount && index->dirPath.size)
    {
        b32 isDeleteClicked = uiButton(ui, Str32Lit("Delete"), APP_BUTTON_WIDTH);
        if (isDeleteClicked)
        {
            g_App.isDeleteConfirmationShown = 1;
        }
    }
    else
    {
        uiDisabledButton(ui, Str32Lit("Delete"), APP_BUTTON_WIDTH);
    }

    uiEndRow(ui);
    Str32 path = str32Concat(&g_App.frame, Str32Lit("s3:"), index->dirPath);
    appDrawMessage(ui, g_App.font, path, APP_TEXT_COLOR);
    appDrawColumnHeader(ui);

    // NOTE: The status line, then the transfers bar.
    f32 statusHeight = APP_ROW_HEIGHT + APP_BUTTON_HEIGHT + 2.0f * UI_SPACING;
    f32 listHeight = fMax(uiGetRemainingLayoutHeight(ui) - statusHeight, APP_ROW_HEIGHT);
    uiBeginScroll(ui, Str32Lit("Files"), &g_App.fileListScroll, 0, listHeight, APP_FILE_LIST_PADDING);
    appDrawFileRows(ui, input, targetDirPath, shouldNavigate);
    if (index->error.size)
    {
        Str32 errorTitle = str32Concat(&g_App.frame, Str32Lit("Couldn't list "), path);
        appDrawMessage(ui, g_App.font, errorTitle, APP_ERROR_COLOR);
        appDrawMessage(ui, g_App.font, index->error, APP_TEXT_COLOR);

        uiBeginRow(ui);
        b32 isRetryClicked = uiButton(ui, Str32Lit("Retry"), APP_BUTTON_WIDTH);
        if (isRetryClicked)
        {
            *targetDirPath = index->dirPath;
            *shouldNavigate = 1;
        }

        b32 isEditClicked = uiButton(ui, Str32Lit("Edit remote"), APP_WIDE_BUTTON_WIDTH);
        if (isEditClicked)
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

    // NOTE: A folder's size isn't known.
    if (selectedCount && isFolderSelected)
    {
        i32 length = stbsp_snprintf(text, sizeof(text), "%u selected - ", selectedCount);
        Str32 selected = appConvertAsciiToStr32(&g_App.frame, text, length);
        status = str32Concat(&g_App.frame, selected, status);
    }
    else if (selectedCount)
    {
        i32 length = stbsp_snprintf(text, sizeof(text), "%u selected (", selectedCount);
        Str32 countText = appConvertAsciiToStr32(&g_App.frame, text, length);
        Str32 sizeText = appFormatSize(&g_App.frame, selectedSize);
        Str32 selected = str32Concat(&g_App.frame, countText, sizeText);
        selected = str32Concat(&g_App.frame, selected, Str32Lit(") - "));
        status = str32Concat(&g_App.frame, selected, status);
    }

    appDrawRowText(ui, g_App.font, status, TextAlign_Left, 0, APP_ROW_HEIGHT, statusColor);
}

static Str32 appGetRemoteField(AppRemote* remote, AppRemoteField field)
{
    Str32 value =
    {
        .data = remote->fields[field],
        .size = remote->lengths[field],
    };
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
    if (!appHasFieldText(name) || name.size > TDB_REMOTE_NAME_SIZE)
    {
        return 0;
    }
    for (uptr i = 0; i < name.size; i += 1)
    {
        if (name.data[i] < ' ' || name.data[i] > '~' || name.data[i] == '[' || name.data[i] == ']')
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
        Str32 remoteName = appGetRemoteField(&g_App.remotes[index], AppRemoteField_Name);
        if (str32Equals(name, remoteName))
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

static void appLoadRemoteSettings(void)
{
    MemoryStack* scratch = &g_App.frame;
    MemoryStackMark mark = mmStackGetMark(scratch);
    SysReadFileResult remotesFile = sysReadFile(scratch, g_App.remotesPath);
    if (remotesFile.wasRead)
    {
        IniReader reader =
        {
            .remaining = remotesFile.data,
        };
        g_App.canWriteRemotes = 1;
        AppRemote* remote = 0;
        u32 fieldsSeen = 0;
        b32 hasLostKey = 0;
        b32 hasInvalidName = 0;

        IniEntry entry = {0};
        while (iniReadNext(&reader, &entry))
        {
            MemoryStackMark entryMark = mmStackGetMark(scratch);
            if (entry.isSection)
            {
                remote = 0;
                fieldsSeen = 0;
                Str32 name = {0};
                b32 isNameValid = appReadRemoteField(scratch, entry.value, TDB_REMOTE_NAME_SIZE, &name) && appIsValidRemoteName(name);
                hasInvalidName |= !isNameValid;
                u32 existingIndex = appFindRemote(name);
                if (isNameValid && g_App.remoteCount < APP_MAX_REMOTES && existingIndex == g_App.remoteCount)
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
                    Str8 noText = {0};
                    value = noText;
                    hasLostKey |= !sysUnprotectText(scratch, entry.value, &value);
                }

                Str32 text = {0};
                u32 fieldBit = 1u << field;
                b32 canReadField = remote && field < AppRemoteField_Count && !(fieldsSeen & fieldBit);
                b32 isFieldRead = canReadField && appReadRemoteField(scratch, value, APP_REMOTE_FIELD_CAPACITY, &text);
                if (isFieldRead)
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

        if (hasInvalidName)
        {
            g_App.remoteError = Str32Lit("remotes.ini has a remote that wasn't loaded: its name must be 1 to 16 ASCII characters, no brackets.");
        }
        else if (hasLostKey)
        {
            g_App.remoteError = Str32Lit("Couldn't decrypt some saved keys. Edit the remote and enter them again.");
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
        IniReader settingsReader =
        {
            .remaining = settingsFile.data,
        };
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
                // NOTE: Any length: a name that is no longer allowed is just not found.
                b32 isSelectionRead = isAppSection && !hasSelection && iniEquals(entry.key, "selected") &&
                    appReadRemoteField(scratch, entry.value, APP_REMOTE_FIELD_CAPACITY, &name);
                if (isSelectionRead)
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

// NOTE: Write the proposed list before changing the live list. A null replacement deletes the indexed remote.
static b32 appWriteRemotes(u32 editedIndex, AppRemote* replacement)
{
    if (!g_App.canWriteRemotes)
    {
        return 0;
    }

    MemoryStack* scratch = &g_App.frame;
    MemoryStackMark mark = mmStackGetMarkNamed(scratch, "remote settings output");
    // NOTE: Base64 takes 4 bytes for every 3. The 32 are for the key name.
    uptr fieldSize = (APP_REMOTE_FIELD_CAPACITY * UTF8_MAX_BYTES + APP_PROTECTION_OVERHEAD) * 4 / 3 + 32;
    IniWriter writer =
    {
        .capacity = APP_MAX_REMOTES * AppRemoteField_Count * fieldSize,
    };
    writer.buffer = mmStackPush(scratch, writer.capacity);
    b32 isWritten = writer.buffer != 0;

    u32 count = g_App.remoteCount + (editedIndex == g_App.remoteCount);
    for (u32 index = 0; isWritten && index < count; index += 1)
    {
        AppRemote* remote = index == editedIndex ? replacement : &g_App.remotes[index];
        if (!remote)
        {
            continue;
        }
        Str32 nameText = appGetRemoteField(remote, AppRemoteField_Name);
        Str8 name = utf8FromStr32(scratch, nameText);
        isWritten = iniWriteSection(&writer, name);
        for (u32 field = AppRemoteField_Endpoint; isWritten && field < AppRemoteField_Count; field += 1)
        {
            const char* key = g_RemoteKeys[field];
            Str8 keyText =
            {
                .data = (u8*)key,
                .size = strlen(key),
            };
            Str32 text = appGetRemoteField(remote, field);
            Str8 value = utf8FromStr32(scratch, text);
            isWritten = !text.size || value.data;
            if (isWritten && appIsProtectedField(field) && value.size)
            {
                Str8 protectedText = {0};
                isWritten = sysProtectText(scratch, value, &protectedText);
                value = protectedText;
            }
            isWritten = isWritten && iniWriteValue(&writer, keyText, value);
        }
    }

    Str8 bytes =
    {
        .data = writer.buffer,
        .size = writer.size,
    };
    isWritten = isWritten && sysWriteFile(scratch, g_App.remotesPath, bytes);
    mmStackRewind(scratch, mark);
    return isWritten;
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
    u8 buffer[TDB_REMOTE_NAME_SIZE * UTF8_MAX_BYTES + 32];
    IniWriter writer =
    {
        .buffer = buffer,
        .capacity = sizeof(buffer),
    };
    b32 isWritten = (!name.size || value.data) && iniWriteSection(&writer, Str8Lit("app")) &&
        iniWriteValue(&writer, Str8Lit("selected"), value);

    Str8 bytes =
    {
        .data = buffer,
        .size = writer.size,
    };
    isWritten = isWritten && sysWriteFile(scratch, g_App.appSettingsPath, bytes);
    mmStackRewind(scratch, mark);
    return isWritten;
}

// NOTE: The texts point into the remote.
static RemoteConnection appGetConnection(AppRemote* remote)
{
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
    RemoteConnection connection = appGetConnection(&g_App.remotes[g_App.selectedRemote]);
    remoteSetConnection(&g_App.remoteFileSource, &connection);
    Str32 bucket = appGetRemoteField(&g_App.remotes[g_App.selectedRemote], AppRemoteField_Bucket);
    fiOpenRoot(&g_App.fileIndex, bucket);

    UiScroll topScroll = {0};
    g_App.fileListScroll = topScroll;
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
    Str32 endpoint = appGetRemoteField(draft, AppRemoteField_Endpoint);
    if (!appHasFieldText(endpoint))
    {
        g_App.remoteError = Str32Lit("Endpoint is required.");
        return;
    }

    Str32 bucket = appGetRemoteField(draft, AppRemoteField_Bucket);
    b32 hasEmptyBucketPart = remoteHasEmptyPathPart(bucket);
    if (hasEmptyBucketPart)
    {
        g_App.remoteError = Str32Lit("Bucket has an empty folder name.");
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
            b32 isNameFree = name.size && appFindRemote(name) == g_App.remoteCount;
            if (isNameFree)
            {
                memcpy(draft->fields[AppRemoteField_Name], name.data, name.size * sizeof(u32));
                draft->lengths[AppRemoteField_Name] = name.size;
                break;
            }
        }
        name = appGetRemoteField(draft, AppRemoteField_Name);
    }

    b32 isNameValid = appIsValidRemoteName(name);
    if (!isNameValid)
    {
        g_App.remoteError = Str32Lit("Use a name of up to 16 ASCII characters, without brackets.");
        return;
    }

    u32 index = g_App.editedRemote;
    u32 existingIndex = appFindRemote(name);
    if (existingIndex < g_App.remoteCount && existingIndex != index)
    {
        g_App.remoteError = Str32Lit("That remote name is already in use.");
        return;
    }

    b32 isSaved = appWriteRemotes(index, draft);
    if (!isSaved)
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
    b32 isSelectionSaved = appWriteSelectedRemote(index);
    g_App.remoteError = isSelectionSaved ? noError : Str32Lit("Couldn't save app.ini.");
    appOpenSelectedRemote();
}

static void appDeleteEditedRemote(void)
{
    u32 index = g_App.editedRemote;
    b32 isSaved = appWriteRemotes(index, 0);
    if (!isSaved)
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
    b32 isSelectionSaved = appWriteSelectedRemote(0);
    g_App.remoteError = isSelectionSaved ? noError : Str32Lit("Couldn't save app.ini.");
    appOpenSelectedRemote();
}

static void appDrawRemoteSetup(UiContext* ui)
{
    const Str32 labels[AppRemoteField_Count] =
    {
        Str32Lit("Name"), Str32Lit("Endpoint"), Str32Lit("Region"), Str32Lit("Access key ID"),
        Str32Lit("Secret"), Str32Lit("Bucket"),
    };
    uiBeginModal(ui, Str32Lit("Remote setup"), APP_REMOTE_SETUP_WIDTH, APP_REMOTE_SETUP_HEIGHT);
    uiBeginScroll(ui, Str32Lit("Remote fields"), &g_App.remoteFormScroll, 0, 0, APP_REMOTE_SETUP_PADDING);
    for (u32 field = 0; field < AppRemoteField_Count; field += 1)
    {
        b32 isSecret = field == AppRemoteField_Secret;
        UiTextBuffer buffer =
        {
            .data = g_App.remoteDraft.fields[field],
            .length = g_App.remoteDraft.lengths[field],
            .capacity = field == AppRemoteField_Name ? TDB_REMOTE_NAME_SIZE : APP_REMOTE_FIELD_CAPACITY,
        };

        uiBeginRow(ui);
        Str32 caption = str32Concat(&g_App.frame, labels[field], Str32Lit(":"));
        appDrawRowText(ui, g_App.font, caption, TextAlign_Left, APP_REMOTE_CAPTION_WIDTH, APP_ROW_HEIGHT, APP_TEXT_COLOR);
        f32 fieldWidth = isSecret ? fMax(uiGetRemainingLayoutWidth(ui) - APP_SHOW_SECRET_WIDTH, 1.0f) : 0.0f;
        u32 flags = isSecret && !g_App.isSecretShown ? UiTextFlag_Password : 0;
        uiTextField(ui, labels[field], &buffer, flags, fieldWidth, 0);
        g_App.remoteDraft.lengths[field] = buffer.length;

        b32 isToggleClicked = isSecret && uiButton(ui, g_App.isSecretShown ? Str32Lit("Hide") : Str32Lit("Show"), 0);
        if (isToggleClicked)
        {
            g_App.isSecretShown = !g_App.isSecretShown;
        }
        uiEndRow(ui);
    }

    uiBeginRow(ui);
    uiDisabledButton(ui, Str32Lit("Test connection"), APP_TEST_CONNECTION_WIDTH);
    b32 isCancelClicked = uiButton(ui, Str32Lit("Cancel"), APP_CLOSE_SETUP_WIDTH);
    if (isCancelClicked)
    {
        g_App.isRemoteSetupShown = 0;
        Str32 noError = {0};
        g_App.remoteError = noError;
    }

    b32 isEditing = g_App.editedRemote < g_App.remoteCount;
    b32 isSaveClicked = uiButton(ui, Str32Lit("Save"), APP_CLOSE_SETUP_WIDTH);
    if (isSaveClicked)
    {
        appSaveRemoteDraft();
    }

    b32 isDeleteClicked = isEditing && uiButton(ui, Str32Lit("Delete remote"), APP_DELETE_REMOTE_WIDTH);
    if (isDeleteClicked)
    {
        appDeleteEditedRemote();
    }

    uiEndRow(ui);
    if (g_App.isRemoteSetupShown && g_App.remoteError.size)
    {
        appDrawMessage(ui, g_App.font, g_App.remoteError, APP_ERROR_COLOR);
    }
    uiEndScroll(ui);
    uiEndModal(ui);
}

static void appDrawRemotePicker(UiContext* ui)
{
    UiItem items[APP_MAX_REMOTES] = {0};
    uiBeginRow(ui);
    if (g_App.remoteCount)
    {
        for (u32 index = 0; index < g_App.remoteCount; index += 1)
        {
            items[index].label = appGetRemoteField(&g_App.remotes[index], AppRemoteField_Name);
        }
        u32 selection = g_App.selectedRemote;
        b32 isPicked = uiDropdown(ui, Str32Lit("Remote"), items, g_App.remoteCount, &selection, APP_REMOTE_PICKER_WIDTH);
        if (isPicked)
        {
            b32 isSaved = appWriteSelectedRemote(selection);
            if (isSaved)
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
        uiDisabledButton(ui, Str32Lit("No remotes"), APP_REMOTE_PICKER_WIDTH);
    }

    if (g_App.remoteCount == APP_MAX_REMOTES)
    {
        uiDisabledButton(ui, Str32Lit("Add remote"), APP_WIDE_BUTTON_WIDTH);
    }
    else
    {
        b32 isAddClicked = uiButton(ui, Str32Lit("Add remote"), APP_WIDE_BUTTON_WIDTH);
        if (isAddClicked)
        {
            appOpenRemoteSetup(g_App.remoteCount);
        }
    }

    b32 isEditClicked = g_App.remoteCount && uiButton(ui, Str32Lit("Edit remote"), APP_WIDE_BUTTON_WIDTH);
    if (isEditClicked)
    {
        appOpenRemoteSetup(g_App.selectedRemote);
    }

    uiEndRow(ui);
    if (!g_App.isRemoteSetupShown && g_App.remoteError.size)
    {
        appDrawMessage(ui, g_App.font, g_App.remoteError, APP_ERROR_COLOR);
    }
}

// NOTE: "3 files and 1 folder with everything in it".
static Str32 appFormatDeletedEntries(u32 fileCount, u32 folderCount)
{
    char text[96];
    i32 length = 0;
    if (fileCount)
    {
        length = stbsp_snprintf(text, sizeof(text), fileCount == 1 ? "%u file" : "%u files", fileCount);
    }
    if (fileCount && folderCount)
    {
        length += stbsp_snprintf(text + length, (int)sizeof(text) - length, " and ");
    }
    if (folderCount)
    {
        length += stbsp_snprintf(text + length, (int)sizeof(text) - length,
            folderCount == 1 ? "%u folder with everything in it" : "%u folders with everything in them", folderCount);
    }
    return appConvertAsciiToStr32(&g_App.frame, text, length);
}

static Scratch appGetScratch(void)
{
    Scratch scratch =
    {
        .first = &g_App.frame,
        .second = &g_App.secondFrame,
    };
    return scratch;
}

static void appStartDelete(void)
{
    Str32 dirMarkerPath = {0};
    b32 needsDirMarker = delNeedsDirMarker(&g_App.fileIndex);
    if (needsDirMarker)
    {
        dirMarkerPath = xferuiMakeDirMarkerFile(g_App.transferUi);
    }

    RemoteConnection connection = appGetConnection(&g_App.remotes[g_App.selectedRemote]);
    Scratch scratch = appGetScratch();
    delStart(&g_App.fileDelete, &g_App.fileIndex, scratch, &connection, dirMarkerPath);
}

static void appDrawDeleteConfirmation(UiContext* ui)
{
    MemoryStack* frame = &g_App.frame;
    FileIndex* index = &g_App.fileIndex;
    u32 fileCount = 0;
    u32 folderCount = 0;
    Str32 names = {0};
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        FileIndexEntry* entry = &index->entries[i];
        if (!entry->isSelected)
        {
            continue;
        }

        u32 shownCount = fileCount + folderCount;
        if (shownCount < APP_DELETE_SHOWN_NAME_COUNT)
        {
            Str32 entryPath = fiGetEntryPath(index, entry);
            Str32 name = appGetLastPathPart(entryPath);
            names = shownCount ? str32Concat(frame, names, Str32Lit(", ")) : names;
            names = str32Concat(frame, names, name);
        }
        fileCount += !entry->isDir;
        folderCount += entry->isDir != 0;
    }

    u32 selectedCount = fileCount + folderCount;
    if (selectedCount > APP_DELETE_SHOWN_NAME_COUNT)
    {
        char text[32];
        i32 length = stbsp_snprintf(text, sizeof(text), ", and %u more", selectedCount - APP_DELETE_SHOWN_NAME_COUNT);
        Str32 moreText = appConvertAsciiToStr32(frame, text, length);
        names = str32Concat(frame, names, moreText);
    }

    Str32 entriesText = appFormatDeletedEntries(fileCount, folderCount);
    Str32 question = str32Concat(frame, Str32Lit("Delete "), entriesText);
    question = str32Concat(frame, question, Str32Lit(" from s3:"));
    question = str32Concat(frame, question, index->dirPath);
    question = str32Concat(frame, question, Str32Lit("?"));

    appDrawMessage(ui, g_App.font, question, APP_TEXT_COLOR);
    appDrawMessage(ui, g_App.font, names, APP_TEXT_COLOR);
    appDrawMessage(ui, g_App.font, Str32Lit("This can't be undone."), APP_ERROR_COLOR);

    uiBeginRow(ui);
    b32 isCancelClicked = uiButton(ui, Str32Lit("Cancel"), APP_BUTTON_WIDTH);
    b32 isDeleteClicked = uiButton(ui, Str32Lit("Delete"), APP_BUTTON_WIDTH);
    uiEndRow(ui);

    if (isCancelClicked || isDeleteClicked)
    {
        g_App.isDeleteConfirmationShown = 0;
    }
    if (isDeleteClicked)
    {
        appStartDelete();
    }
}

static void appDrawDeleteProgress(UiContext* ui)
{
    FileDelete* fileDelete = &g_App.fileDelete;
    char text[64];
    i32 length = stbsp_snprintf(text, sizeof(text), "Deleting %u of %u", fileDelete->finishedCount, fileDelete->selectedCount);
    Str32 progress = appConvertAsciiToStr32(&g_App.frame, text, length);
    appDrawMessage(ui, g_App.font, progress, APP_TEXT_COLOR);

    if (fileDelete->isCanceling)
    {
        uiDisabledButton(ui, Str32Lit("Canceling"), APP_BUTTON_WIDTH);
        return;
    }

    b32 isCancelClicked = uiButton(ui, Str32Lit("Cancel"), APP_BUTTON_WIDTH);
    if (isCancelClicked)
    {
        delCancel(fileDelete, &g_App.frame);
    }
}

static void appDrawDeleteError(UiContext* ui)
{
    FileDelete* fileDelete = &g_App.fileDelete;
    Str32 message = Str32Lit("Nothing was deleted: the folder's .dir, which keeps it when it's empty, couldn't be uploaded.");
    if (fileDelete->failedCount)
    {
        char text[64];
        i32 length = stbsp_snprintf(text, sizeof(text), "Couldn't delete %u of %u. The first error:", fileDelete->failedCount,
            fileDelete->selectedCount);
        message = appConvertAsciiToStr32(&g_App.frame, text, length);
    }
    appDrawMessage(ui, g_App.font, message, APP_TEXT_COLOR);
    appDrawMessage(ui, g_App.font, fileDelete->error, APP_ERROR_COLOR);

    b32 isCloseClicked = uiButton(ui, Str32Lit("Close"), APP_BUTTON_WIDTH);
    if (isCloseClicked)
    {
        Str32 noError = {0};
        fileDelete->error = noError;
    }
}

static b32 appIsDeleteWindowOpen(void)
{
    return g_App.isDeleteConfirmationShown || g_App.fileDelete.isRunning || g_App.fileDelete.error.size;
}

static void appDrawDeleteWindow(UiContext* ui)
{
    uiBeginModal(ui, Str32Lit("Delete files"), APP_DELETE_WINDOW_WIDTH, APP_DELETE_WINDOW_HEIGHT);
    uiBeginScroll(ui, Str32Lit("Delete body"), &g_App.deleteWindowScroll, 0.0f, 0.0f, APP_REMOTE_SETUP_PADDING);
    if (g_App.isDeleteConfirmationShown)
    {
        appDrawDeleteConfirmation(ui);
    }
    else if (g_App.fileDelete.isRunning)
    {
        appDrawDeleteProgress(ui);
    }
    else
    {
        appDrawDeleteError(ui);
    }
    uiEndScroll(ui);
    uiEndModal(ui);
}

b32 appInit(const SysInfo* systemInfo, Str8 exeDirectory, Str8* args, u32 argCount, b32 isOverlayScript)
{
    // NOTE: Address space only; pages are committed as the stacks grow.
    g_App.permanent = mmStackReserve(Gigabytes(1));
    g_App.transferBatch = mmStackReserve(Gigabytes(1));
    g_App.frame = mmStackReserve(Gigabytes(1));
    g_App.secondFrame = mmStackReserve(Gigabytes(1));
    if (!g_App.permanent.memory || !g_App.transferBatch.memory || !g_App.frame.memory || !g_App.secondFrame.memory)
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
    uiLoadAtlas(&g_App.frame, &g_App.permanent, exeDirectory);

    Scratch scratch = appGetScratch();
    g_App.transferUi = xferuiCreate(&g_App.permanent, &g_App.transferBatch, scratch, &g_App.runner, g_App.isScript, g_App.font,
        exeDirectory);
    if (!g_App.transferUi)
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
    return g_App.isRemoteSetupShown || xferuiIsWindowOpen(g_App.transferUi) || appIsDeleteWindowOpen();
}

static TransferUpdateResult appUpdateTransfers(void)
{
    TransferRemote remotes[APP_MAX_REMOTES];
    for (u32 i = 0; i < g_App.remoteCount; i += 1)
    {
        TransferRemote remote =
        {
            .name = appGetRemoteField(&g_App.remotes[i], AppRemoteField_Name),
            .connection = appGetConnection(&g_App.remotes[i]),
        };
        remotes[i] = remote;
    }

    f64 nowSeconds = sysGetSeconds();
    return xferuiUpdate(g_App.transferUi, remotes, g_App.remoteCount, nowSeconds);
}

// NOTE: Returns 1 once the delete finished.
static b32 appUpdateDelete(void)
{
    RemoteConnection connection = appGetConnection(&g_App.remotes[g_App.selectedRemote]);
    Scratch scratch = appGetScratch();
    f64 nowSeconds = sysGetSeconds();
    return delUpdate(&g_App.fileDelete, &g_App.fileIndex, scratch, &connection, nowSeconds);
}

b32 appUpdate(SysInput* input, f32 deltaSeconds)
{
    (void)deltaSeconds;
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 isScriptRunning = srunBeginUpdate(&g_App.runner, g_App.ui, &frameInput);

    b32 isLoading = fiUpdate(&g_App.fileIndex);

    MemoryStackMark frameStart = mmStackGetMarkNamed(&g_App.frame, "file list");
    MemoryStackMark secondFrameStart = mmStackGetMarkNamed(&g_App.secondFrame, "update");
    TransferUpdateResult transferResult = appUpdateTransfers();

    b32 isDeleteFinished = appUpdateDelete();

    // NOTE: So the folder shows what was uploaded into it, and no longer what was deleted. The list is the work list of a
    // delete, from the confirmation on: it isn't replaced before the end.
    if (transferResult.didUploadsFinish && g_App.fileIndex.dirPath.size && !isLoading)
    {
        g_App.shouldListAgain = 1;
    }

    b32 isListInUse = g_App.isDeleteConfirmationShown || g_App.fileDelete.isRunning;
    if (isDeleteFinished || (g_App.shouldListAgain && !isListInUse))
    {
        fiOpenDir(&g_App.fileIndex, g_App.fileIndex.dirPath);
        g_App.selectionAnchor = APP_NO_SELECTION_ANCHOR;
        g_App.shouldListAgain = 0;
        isLoading = 1;
    }

    b32 wantsPaste = !g_App.isScript && uiWantsPaste(g_App.ui, &frameInput);
    if (wantsPaste)
    {
        Str8 clipboard = {0};
        b32 hasClipboardText = sysGetClipboardText(&g_App.frame, &clipboard);
        if (hasClipboardText)
        {
            Str32 text = utf8ToStr32(&g_App.frame, clipboard);
            if (!clipboard.size || text.data)
            {
                uiSetClipboard(g_App.ui, text);
            }
        }
    }

    b32 wasRemoteSetupShown = g_App.isRemoteSetupShown;
    b32 wasTransferWindowOpen = xferuiIsWindowOpen(g_App.transferUi);
    b32 wasDeleteWindowOpen = appIsDeleteWindowOpen();
    b32 isModalOpen = appIsModalOpen();
    if (isModalOpen)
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
    b32 shouldUploadFolder = 0;
    b32 shouldDownload = 0;
    if (g_App.remoteCount)
    {
        appDrawFileList(g_App.ui, &frameInput, &targetDirPath, &shouldNavigate, &shouldEditRemote, &shouldUpload,
            &shouldUploadFolder, &shouldDownload);
    }

    xferuiDrawBar(g_App.transferUi, g_App.ui);
    if (wasRemoteSetupShown)
    {
        appDrawRemoteSetup(g_App.ui);
    }
    else if (wasTransferWindowOpen)
    {
        xferuiDrawWindow(g_App.transferUi, g_App.ui);
    }
    else if (wasDeleteWindowOpen)
    {
        appDrawDeleteWindow(g_App.ui);
    }

    b32 hasUiChanged = uiEnd(g_App.ui);
    Str32 copied = uiGetCopiedText(g_App.ui);
    if (!g_App.isScript && copied.size)
    {
        Str8 copiedText = utf8FromStr32(&g_App.frame, copied);
        sysSetClipboardText(copiedText);
    }

    if (shouldNavigate)
    {
        fiOpenDir(&g_App.fileIndex, targetDirPath);
        g_App.selectionAnchor = APP_NO_SELECTION_ANCHOR;
        UiScroll topScroll = {0};
        g_App.fileListScroll = topScroll;
    }
    // NOTE: After uiEnd: a native dialog blocks this update until it closes.
    Str32 selectedRemoteName = appGetRemoteField(&g_App.remotes[g_App.selectedRemote], AppRemoteField_Name);
    if (shouldUpload)
    {
        xferuiStartUploads(g_App.transferUi, &g_App.fileIndex, selectedRemoteName);
    }
    if (shouldUploadFolder)
    {
        xferuiStartFolderUpload(g_App.transferUi, &g_App.fileIndex, selectedRemoteName);
    }
    if (shouldDownload)
    {
        xferuiStartDownloads(g_App.transferUi, &g_App.fileIndex, selectedRemoteName);
    }
    if (shouldEditRemote)
    {
        appOpenRemoteSetup(g_App.selectedRemote);
    }

    b32 isDropAllowed = appCanUpload() && !appIsModalOpen();
    sysSetDropAllowed(isDropAllowed && !g_App.isScript);

    Str8* droppedPaths = 0;
    u32 droppedPathCount = 0;
    b32 isDropped = 0;
    if (g_App.isScript)
    {
        isDropped = srunTakeDroppedPaths(&g_App.runner, &g_App.frame, &droppedPaths, &droppedPathCount);
    }
    else
    {
        isDropped = sysTakeDroppedPaths(&g_App.frame, &droppedPaths, &droppedPathCount);
    }

    // NOTE: A drop can arrive just after it stopped being allowed: it is taken all the same, so it doesn't wait for later.
    if (isDropped && isDropAllowed)
    {
        xferuiStartDroppedUploads(g_App.transferUi, &g_App.fileIndex, selectedRemoteName, droppedPaths, droppedPathCount);
    }

    srunEndUpdate(&g_App.runner, &g_App.frame);
    sysRecordAppStats(&g_App.permanent, &g_App.frame, g_App.ui, &g_App.list);
    mmStackRewind(&g_App.secondFrame, secondFrameStart);
    mmStackRewind(&g_App.frame, frameStart);
    return hasUiChanged || isScriptRunning || shouldNavigate || shouldEditRemote || isLoading || shouldUpload ||
        shouldUploadFolder || shouldDownload || isDropped || transferResult.isActive ||
        g_App.fileDelete.isRunning;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    srunEndRender(&g_App.runner, &g_App.frame);
}

#undef MM_SCOPE_NAME
