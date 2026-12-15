#define MM_SCOPE_NAME "App"

#include "App.h"
#include "FileIndex.h"
#include "Ini.h"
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
    UiWindow remoteWindow;
    UiScroll remoteFormScroll;
    b32 isRemoteSetupShown;
    b32 isSecretShown;
    Str32 remoteError;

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

static void appLoadRemoteSettings(void)
{
    MemoryStack* scratch = &g_App.frame;
    MemoryStackMark mark = mmStackGetMark(scratch);
    IniReader reader = {0};
    b32 isMissing;
    if (sysReadOptionalFile(scratch, g_App.remotesPath, &reader.remaining, &isMissing))
    {
        g_App.canWriteRemotes = 1;
        AppRemote* remote = 0;
        u32 fieldsSeen = 0;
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
                    remote = &g_App.remotes[g_App.remoteCount++];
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
                Str32 text = {0};
                u32 fieldBit = 1u << field;
                if (remote && field < AppRemoteField_Count && !(fieldsSeen & fieldBit) &&
                    appReadRemoteField(scratch, entry.value, APP_REMOTE_FIELD_CAPACITY, &text))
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
    }
    else
    {
        g_App.canWriteRemotes = isMissing;
    }

    IniReader settingsReader = {0};
    if (sysReadOptionalFile(scratch, g_App.appSettingsPath, &settingsReader.remaining, &isMissing))
    {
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
        g_App.canWriteAppSettings = isMissing;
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
    uptr fieldSize = APP_REMOTE_FIELD_CAPACITY * UTF8_MAX_BYTES + 32;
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
            ok = (!text.size || value.data) && iniWriteValue(&writer, keyText, value);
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

static void appOpenRemoteSetup(u32 index)
{
    AppRemote empty = {0};
    UiWindow window = {.x = 24.0f, .y = 52.0f, .width = 500.0f, .height = 344.0f};
    UiScroll scroll = {0};
    Str32 noError = {0};
    g_App.editedRemote = index;
    g_App.remoteDraft = index < g_App.remoteCount ? g_App.remotes[index] : empty;
    g_App.remoteWindow = window;
    g_App.remoteFormScroll = scroll;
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
            char text[32];
            i32 length = stbsp_snprintf(text, sizeof(text), "Remote %u", suffix);
            name = appConvertAsciiToStr32(&g_App.frame, text, length);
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
    u32 existing = appFindRemote(name);
    if (existing < g_App.remoteCount && existing != index)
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
}

static void appDrawRemoteSetup(UiContext* ui)
{
    const Str32 labels[AppRemoteField_Count] =
    {
        Str32Lit("Name"), Str32Lit("Endpoint"), Str32Lit("Region"), Str32Lit("Access key ID"),
        Str32Lit("Secret"), Str32Lit("Bucket"),
    };
    uiBeginWindow(ui, Str32Lit("Remote setup"), &g_App.remoteWindow, &g_App.isRemoteSetupShown);
    if (!g_App.isRemoteSetupShown)
    {
        Str32 noError = {0};
        g_App.remoteError = noError;
        uiEndWindow(ui);
        return;
    }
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
        appDrawRowText(ui, caption, TextAlign_Left, 106.0f);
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
    if (uiButton(ui, Str32Lit("Save"), 72.0f))
    {
        appSaveRemoteDraft();
    }
    uiEndRow(ui);
    if (g_App.isRemoteSetupShown && g_App.remoteError.size)
    {
        appDrawMessage(ui, g_App.remoteError);
    }
    uiEndScroll(ui);
    uiEndWindow(ui);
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
        if (uiDropdown(ui, Str32Lit("Remote"), items, g_App.remoteCount, &selection, 180.0f))
        {
            if (appWriteSelectedRemote(selection))
            {
                g_App.selectedRemote = selection;
                Str32 noError = {0};
                g_App.remoteError = noError;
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
    if (g_App.remoteCount == APP_MAX_REMOTES)
    {
        uiDisabledButton(ui, Str32Lit("Add remote"), 100.0f);
    }
    else if (uiButton(ui, Str32Lit("Add remote"), 100.0f))
    {
        appOpenRemoteSetup(g_App.remoteCount);
    }
    if (g_App.remoteCount && uiButton(ui, Str32Lit("Edit remote"), 100.0f))
    {
        appOpenRemoteSetup(g_App.selectedRemote);
    }
    if (g_App.remoteCount && uiButton(ui, Str32Lit("Delete remote"), 108.0f))
    {
        u32 index = g_App.selectedRemote;
        if (appWriteRemotes(index, 0))
        {
            g_App.remoteCount -= 1;
            if (index < g_App.remoteCount)
            {
                memmove(&g_App.remotes[index], &g_App.remotes[index + 1],
                    (g_App.remoteCount - index) * sizeof(AppRemote));
            }
            g_App.selectedRemote = 0;
            Str32 noError = {0};
            g_App.remoteError = appWriteSelectedRemote(0) ? noError : Str32Lit("Couldn't save app.ini.");
        }
        else
        {
            g_App.remoteError = Str32Lit("Couldn't save remotes.ini.");
        }
    }
    uiEndRow(ui);
    if (!g_App.isRemoteSetupShown && g_App.remoteError.size)
    {
        appDrawMessage(ui, g_App.remoteError);
    }
}

b32 appInit(const SysInfo* systemInfo, Str8 exeDirectory, Str8* args, u32 argCount, b32 isOverlayScript)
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
    const char* configFileName = g_App.isScript ? "remote-test.conf" : "remote.conf";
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
    uiBegin(g_App.ui, &frameInput, &g_App.list);
    b32 wasRemoteSetupShown = g_App.isRemoteSetupShown;
    // NOTE: Keep drawing the file list behind the setup window, with mouse interaction reserved for the window.
    Vector2 mouse = frameInput.mouse;
    f32 wheel = frameInput.wheel;
    if (wasRemoteSetupShown)
    {
        frameInput.mouse.x = -1.0f;
        frameInput.mouse.y = -1.0f;
        frameInput.wheel = 0.0f;
    }
    appDrawRemotePicker(g_App.ui);
    Str32 targetDirPath = {0};
    b32 shouldNavigate = appDrawFileList(g_App.ui, &targetDirPath);
    frameInput.mouse = mouse;
    frameInput.wheel = wheel;
    if (wasRemoteSetupShown)
    {
        appDrawRemoteSetup(g_App.ui);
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
