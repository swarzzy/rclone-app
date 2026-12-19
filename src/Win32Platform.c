#define MM_SCOPE_NAME "Platform"

#include "Base.h"
#include "Platform.h"
#include "Input.h"
#include "Renderer.h"
#include "App.h"
#include "DebugOverlay.h"
#include "Rclone.h"
#include "ScriptRunner.h"

#define COBJMACROS // NOTE: C calls to COM interfaces: IFileDialog_Show(dialog, ...) for dialog->lpVtbl->Show(dialog, ...).
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <limits.h>
#include <stdarg.h>
#include <string.h>

#define STB_SPRINTF_IMPLEMENTATION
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

#define UPDATE_STEP (1.0 / 120.0)
// NOTE: Caps catch-up updates after a stall (a window move, a debugger break).
#define MAX_UPDATE_LAG (8.0 * UPDATE_STEP)
#define CLEAR_COLOR DrawColor(30, 30, 34, 255)
#define WINDOW_WIDTH 1280 // NOTE: At 96 DPI; scaled to the monitor's DPI.
#define WINDOW_HEIGHT 720
#define LOG_LINE_MAX 2048 // NOTE: Bytes per log line, newline included; longer messages are cut.
// NOTE: APP_NAME comes from the build, one per exe: the window title and class, message box captions, the log file.
#define Win32WideLiteral(text) L##text
#define Win32Wide(text) Win32WideLiteral(text)
#define APP_NAME_W Win32Wide(APP_NAME)

typedef struct Win32State
{
    HWND window;
    u32 width;
    u32 height;
    b32 dirty; // NOTE: The window needs a repaint (resized, uncovered, input arrived).
    b32 trackingMouseLeave;
    b32 sizing; // NOTE: Inside the modal move/size loop, between WM_ENTERSIZEMOVE and WM_EXITSIZEMOVE.
    b32 fixedSize; // NOTE: The app set the size, so the window opens at it, not minimized or maximized.
    f64 lastTime;
    f64 lag; // NOTE: Time not yet consumed by fixed-step updates.
    b32 animating;
    b32 isOverlaySuspended;
    HANDLE timer;
    HANDLE logOutput; // NOTE: Console or redirected stdout; 0 when there is neither.
    b32 logToConsole;
    HANDLE logFile; // NOTE: 0 when the exe's folder isn't writable.
    f64 secondsPerTick;
    f64 startSeconds;
    u16 highSurrogate; // NOTE: First half of a UTF-16 pair from WM_CHAR, waiting for the second.
} Win32State;

static Win32State g_Win32;
static SysInput g_Input = {0};
static SysInfo g_SystemInfo = {0};
static BlockAllocator g_TextureBlocks;
static ScriptRunner g_OverlayScript;
static MemoryStack g_OverlayScriptMemory;
static UiContext* g_OverlayScriptUi;

void* sysReservePages(uptr size)
{
    return VirtualAlloc(0, size, MEM_RESERVE, PAGE_NOACCESS);
}

b32 sysCommitPages(void* memory, uptr size)
{
    return VirtualAlloc(memory, size, MEM_COMMIT, PAGE_READWRITE) != 0;
}

void sysDecommitPages(void* memory, uptr size)
{
    VirtualFree(memory, size, MEM_DECOMMIT);
}

void sysFreePages(void* memory)
{
    VirtualFree(memory, 0, MEM_RELEASE);
}

void sysRecordAppStats(const MemoryStack* permanent, const MemoryStack* frame, UiContext* ui, const DrawList* list)
{
    ovlRecordAppStats(permanent, frame, ui, list);
}

f64 sysGetSeconds(void)
{
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (f64)counter.QuadPart * g_Win32.secondsPerTick;
}

void sysQuit(i32 exitCode)
{
    PostQuitMessage(exitCode);
}

void sysSetWindowSize(u32 width, u32 height)
{
    UINT dpi = GetDpiForWindow(g_Win32.window);
    RECT rect =
    {
        .left = 0,
        .top = 0,
        .right = (LONG)width,
        .bottom = (LONG)height,
    };
    AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    SetWindowPos(g_Win32.window, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    g_Win32.fixedSize = 1;
}

void sysLog(LogLevel level, const char* format, ...)
{
    static const char* levelNames[LogLevel_Count] =
    {
        [LogLevel_Debug] = "debug",
        [LogLevel_Info] = "info ",
        [LogLevel_Error] = "error",
    };
    Assert((u32)level < LogLevel_Count);

    char line[LOG_LINE_MAX];
    f64 seconds = sysGetSeconds() - g_Win32.startSeconds;
    int size = stbsp_snprintf(line, LOG_LINE_MAX, "%9.3f %s ", seconds, levelNames[level]);

    // NOTE: Leaves room for the newline. A longer message is cut.
    int room = LOG_LINE_MAX - size - 1;
    va_list args;
    va_start(args, format);
    int messageSize = stbsp_vsnprintf(line + size, room, format, args);
    va_end(args);
    if (messageSize > 0)
    {
        size += iMin(messageSize, room - 1);
    }
    line[size] = '\n';
    size += 1;

    wchar_t wide[LOG_LINE_MAX + 1];
    int wideCount = MultiByteToWideChar(CP_UTF8, 0, line, size, wide, LOG_LINE_MAX);
    wide[wideCount] = 0;
    OutputDebugStringW(wide);
    if (g_Win32.logToConsole)
    {
        // NOTE: WriteConsoleW prints UTF-8 text right whatever the console's code page is.
        DWORD written;
        WriteConsoleW(g_Win32.logOutput, wide, (DWORD)wideCount, &written, NULL);
    }
    else if (g_Win32.logOutput)
    {
        DWORD written;
        WriteFile(g_Win32.logOutput, line, (DWORD)size, &written, NULL);
    }
    if (g_Win32.logFile)
    {
        DWORD written;
        WriteFile(g_Win32.logFile, line, (DWORD)size, &written, NULL);
    }
}

// NOTE: A GUI exe starts without a console. Logs go to stdout when it was redirected, else to the console the
// app was started from; debug builds open their own console when there is none.
static void win32InitLog(void)
{
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!output || output == INVALID_HANDLE_VALUE)
    {
        output = 0;
        if (AttachConsole(ATTACH_PARENT_PROCESS) || (BUILD_DEBUG && AllocConsole()))
        {
            output = GetStdHandle(STD_OUTPUT_HANDLE);
        }
    }
    if (output == INVALID_HANDLE_VALUE)
    {
        output = 0;
    }
    DWORD mode;
    g_Win32.logOutput = output;
    g_Win32.logToConsole = output && GetConsoleMode(output, &mode);

    // NOTE: <APP_NAME>.log next to the exe, replaced each run. Opened for appending, so lines written from
    // several threads land whole, one after another.
    wchar_t path[1024];
    DWORD length = GetModuleFileNameW(NULL, path, ArrayCount(path));
    if (length == 0 || length == ArrayCount(path))
    {
        return;
    }
    DWORD folderLength = length;
    while (folderLength > 0 && path[folderLength - 1] != L'\\')
    {
        folderLength -= 1;
    }
    const wchar_t* fileName = APP_NAME_W L".log";
    if (folderLength + (DWORD)lstrlenW(fileName) >= ArrayCount(path))
    {
        return;
    }
    lstrcpyW(path + folderLength, fileName);
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE)
    {
        g_Win32.logFile = file;
    }
}

// Pushes a NUL-terminated UTF-16 copy of s with room for extraChars more characters. Returns 0
// on invalid UTF-8 or when the stack is full.
static wchar_t* win32ToWide(MemoryStack* stack, Str8 s, u32 extraChars)
{
    int count = 0;
    if (s.size > 0)
    {
        if (s.size > INT_MAX)
        {
            return 0;
        }
        count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)s.data, (int)s.size, NULL, 0);
        if (count == 0)
        {
            return 0;
        }
    }
    wchar_t* wide = mmStackPushAligned(stack, ((uptr)count + extraChars + 1) * sizeof(wchar_t), sizeof(wchar_t));
    if (!wide)
    {
        return 0;
    }
    if (count > 0)
    {
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)s.data, (int)s.size, wide, count);
    }
    wide[count] = 0;
    return wide;
}

// Pushes a UTF-8 copy of count UTF-16 units.
static b32 win32FromWide(MemoryStack* stack, const wchar_t* wide, int count, Str8* out)
{
    Str8 result = {0};
    if (count > 0)
    {
        int size = WideCharToMultiByte(CP_UTF8, 0, wide, count, NULL, 0, NULL, NULL);
        if (size == 0)
        {
            return 0;
        }
        result.data = mmStackPushAligned(stack, (uptr)size, 1);
        if (!result.data)
        {
            return 0;
        }
        result.size = (uptr)size;
        WideCharToMultiByte(CP_UTF8, 0, wide, count, (char*)result.data, size, NULL, NULL);
    }
    *out = result;
    return 1;
}

// TODO: Paths over MAX_PATH need a \\?\ prefix or a longPathAware manifest.
SysReadFileResult sysReadFile(MemoryStack* stack, Str8 path)
{
    SysReadFileResult result = {0};
    MemoryStackMark mark = mmStackGetMark(stack);
    wchar_t* widePath = win32ToWide(stack, path, 0);
    if (!widePath)
    {
        return result;
    }

    // NOTE: Share everything, so a file another process is writing (an rclone log) can still be read.
    HANDLE file = CreateFileW(widePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
    {
        DWORD error = GetLastError();
        result.isMissing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    mmStackRewind(stack, mark);
    if (file == INVALID_HANDLE_VALUE)
    {
        return result;
    }

    LARGE_INTEGER size;
    if (GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= 0xFFFFFFFF)
    {
        uptr fileSize = (uptr)size.QuadPart;
        mmStackGetMarkNamed(stack, "file buffer");
        u8* data = mmStackPushAligned(stack, fileSize, 1);
        DWORD bytesRead = 0;
        if (!fileSize || (data && ReadFile(file, data, (DWORD)fileSize, &bytesRead, NULL) && bytesRead == fileSize))
        {
            result.data.data = data;
            result.data.size = fileSize;
            result.wasRead = 1;
        }
    }
    CloseHandle(file);
    if (!result.wasRead)
    {
        mmStackRewind(stack, mark);
    }
    return result;
}

b32 sysWriteFile(MemoryStack* scratch, Str8 path, Str8 data)
{
    if (data.size > 0xFFFFFFFF)
    {
        return 0;
    }
    MemoryStackMark mark = mmStackGetMark(scratch);
    b32 ok = 0;
    static volatile LONG64 g_TempFileSequence;
    char suffix[40];
    i32 suffixSize = stbsp_snprintf(suffix, sizeof(suffix), ".%08x-%016llx.tmp",
        (u32)GetCurrentProcessId(), (unsigned long long)InterlockedIncrement64(&g_TempFileSequence));
    wchar_t* widePath = win32ToWide(scratch, path, 0);
    wchar_t* tempPath = win32ToWide(scratch, path, (u32)suffixSize);
    if (widePath && tempPath)
    {
        wchar_t* wideSuffix = tempPath + lstrlenW(tempPath);
        for (i32 index = 0; index <= suffixSize; index += 1)
        {
            wideSuffix[index] = (wchar_t)suffix[index];
        }
        HANDLE file = CreateFileW(tempPath, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE)
        {
            b32 written = 1;
            if (data.size > 0)
            {
                DWORD writtenSize = 0;
                written = WriteFile(file, data.data, (DWORD)data.size, &writtenSize, NULL) && writtenSize == data.size;
            }
            // NOTE: Flush before the rename, or a power cut can leave the new name pointing at empty data.
            if (written)
            {
                written = FlushFileBuffers(file);
            }
            CloseHandle(file);
            if (written)
            {
                ok = MoveFileExW(tempPath, widePath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            }
            if (!ok)
            {
                DeleteFileW(tempPath);
            }
        }
    }
    mmStackRewind(scratch, mark);
    return ok;
}

SysFileInfo sysGetFileInfo(MemoryStack* scratch, Str8 path)
{
    SysFileInfo info = {0};
    MemoryStackMark mark = mmStackGetMark(scratch);
    wchar_t* widePath = win32ToWide(scratch, path, 0);
    WIN32_FILE_ATTRIBUTE_DATA attributes = {0};
    if (widePath && GetFileAttributesExW(widePath, GetFileExInfoStandard, &attributes) &&
        !(attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    {
        info.doesExist = 1;
        info.size = ((uptr)attributes.nFileSizeHigh << 32) | attributes.nFileSizeLow;
    }
    mmStackRewind(scratch, mark);
    return info;
}

static b32 win32GetShellItemPath(MemoryStack* stack, IShellItem* item, Str8* path)
{
    wchar_t* widePath = 0;
    b32 ok = SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &widePath)) &&
        win32FromWide(stack, widePath, lstrlenW(widePath), path);
    CoTaskMemFree(widePath);
    return ok;
}

b32 sysShowSaveDialog(MemoryStack* stack, Str8 fileName, Str8* path)
{
    IFileSaveDialog* dialog = 0;
    if (FAILED(CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileSaveDialog, (void**)&dialog)))
    {
        return 0;
    }
    wchar_t* wideName = win32ToWide(stack, fileName, 0);
    if (wideName)
    {
        IFileSaveDialog_SetFileName(dialog, wideName);
    }
    FILEOPENDIALOGOPTIONS options = 0;
    b32 ok = 0;
    IShellItem* item = 0;
    // NOTE: No "replace it?" here: the app asks about an existing file itself, as for every transfer.
    if (SUCCEEDED(IFileSaveDialog_GetOptions(dialog, &options)) &&
        SUCCEEDED(IFileSaveDialog_SetOptions(dialog, (options | FOS_FORCEFILESYSTEM) & ~FOS_OVERWRITEPROMPT)) &&
        SUCCEEDED(IFileSaveDialog_Show(dialog, g_Win32.window)) && SUCCEEDED(IFileSaveDialog_GetResult(dialog, &item)))
    {
        ok = win32GetShellItemPath(stack, item, path);
        IShellItem_Release(item);
    }
    IFileSaveDialog_Release(dialog);
    return ok;
}

b32 sysShowOpenFilesDialog(MemoryStack* stack, Str8** paths, u32* pathCount)
{
    IFileOpenDialog* dialog = 0;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&dialog)))
    {
        return 0;
    }
    FILEOPENDIALOGOPTIONS options = 0;
    b32 ok = 0;
    IShellItemArray* items = 0;
    DWORD itemCount = 0;
    if (SUCCEEDED(IFileOpenDialog_GetOptions(dialog, &options)) &&
        SUCCEEDED(IFileOpenDialog_SetOptions(dialog, options | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST)) &&
        SUCCEEDED(IFileOpenDialog_Show(dialog, g_Win32.window)) && SUCCEEDED(IFileOpenDialog_GetResults(dialog, &items)))
    {
        if (SUCCEEDED(IShellItemArray_GetCount(items, &itemCount)))
        {
            *paths = mmStackPushAligned(stack, itemCount * sizeof(Str8), _Alignof(Str8));
            ok = *paths != 0;
        }
        for (DWORD i = 0; ok && i < itemCount; i += 1)
        {
            IShellItem* item = 0;
            ok = SUCCEEDED(IShellItemArray_GetItemAt(items, i, &item));
            if (ok)
            {
                ok = win32GetShellItemPath(stack, item, &(*paths)[i]);
                IShellItem_Release(item);
            }
        }
        IShellItemArray_Release(items);
    }
    *pathCount = ok ? (u32)itemCount : 0;
    IFileOpenDialog_Release(dialog);
    return ok;
}

b32 sysShowFolderDialog(MemoryStack* stack, Str8* path)
{
    IFileOpenDialog* dialog = 0;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&dialog)))
    {
        return 0;
    }
    FILEOPENDIALOGOPTIONS options = 0;
    b32 ok = 0;
    IShellItem* item = 0;
    if (SUCCEEDED(IFileOpenDialog_GetOptions(dialog, &options)) &&
        SUCCEEDED(IFileOpenDialog_SetOptions(dialog, options | FOS_FORCEFILESYSTEM | FOS_PICKFOLDERS)) &&
        SUCCEEDED(IFileOpenDialog_Show(dialog, g_Win32.window)) && SUCCEEDED(IFileOpenDialog_GetResult(dialog, &item)))
    {
        ok = win32GetShellItemPath(stack, item, path);
        IShellItem_Release(item);
    }
    IFileOpenDialog_Release(dialog);
    return ok;
}

b32 sysGetClipboardText(MemoryStack* stack, Str8* text)
{
    if (!OpenClipboard(g_Win32.window))
    {
        return 0;
    }
    b32 ok = 0;
    HANDLE memory = GetClipboardData(CF_UNICODETEXT);
    if (memory)
    {
        const wchar_t* wide = GlobalLock(memory);
        if (wide)
        {
            // NOTE: Another process wrote this block; don't trust it to hold a NUL.
            SIZE_T maxCount = GlobalSize(memory) / sizeof(wchar_t);
            SIZE_T count = 0;
            while (count < maxCount && count < INT_MAX && wide[count])
            {
                count += 1;
            }
            ok = win32FromWide(stack, wide, (int)count, text);
            GlobalUnlock(memory);
        }
    }
    CloseClipboard();
    return ok;
}

b32 sysSetClipboardText(Str8 text)
{
    if (text.size > INT_MAX)
    {
        return 0;
    }
    int count = 0;
    if (text.size > 0)
    {
        count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)text.data, (int)text.size, NULL, 0);
        if (count == 0)
        {
            return 0;
        }
    }
    // NOTE: The clipboard takes ownership of a GlobalAlloc block; this is OS memory, not ours.
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)count + 1) * sizeof(wchar_t));
    if (!memory)
    {
        return 0;
    }
    wchar_t* wide = GlobalLock(memory);
    if (!wide)
    {
        GlobalFree(memory);
        return 0;
    }
    if (count > 0)
    {
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)text.data, (int)text.size, wide, count);
    }
    wide[count] = 0;
    GlobalUnlock(memory);

    // NOTE: OpenClipboard needs our window: with NULL, EmptyClipboard leaves no owner and SetClipboardData fails.
    b32 ok = 0;
    if (OpenClipboard(g_Win32.window))
    {
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory))
        {
            ok = 1;
        }
        CloseClipboard();
    }
    if (!ok)
    {
        GlobalFree(memory);
    }
    return ok;
}

static Key win32KeyFromVk(WPARAM vk)
{
    if (vk >= 'A' && vk <= 'Z')
    {
        return Key_A + (Key)(vk - 'A');
    }
    if (vk >= VK_F1 && vk <= VK_F12)
    {
        return Key_F1 + (Key)(vk - VK_F1);
    }
    switch (vk)
    {
        case VK_TAB:
        {
            return Key_Tab;
        }
        case VK_LEFT:
        {
            return Key_Left;
        }
        case VK_RIGHT:
        {
            return Key_Right;
        }
        case VK_UP:
        {
            return Key_Up;
        }
        case VK_DOWN:
        {
            return Key_Down;
        }
        case VK_PRIOR:
        {
            return Key_PageUp;
        }
        case VK_NEXT:
        {
            return Key_PageDown;
        }
        case VK_HOME:
        {
            return Key_Home;
        }
        case VK_END:
        {
            return Key_End;
        }
        case VK_INSERT:
        {
            return Key_Insert;
        }
        case VK_DELETE:
        {
            return Key_Delete;
        }
        case VK_BACK:
        {
            return Key_Backspace;
        }
        case VK_SPACE:
        {
            return Key_Space;
        }
        case VK_RETURN:
        {
            return Key_Enter;
        }
        case VK_ESCAPE:
        {
            return Key_Escape;
        }
        // NOTE: Left and right modifiers share one key. Releasing one while holding the other reads as up.
        case VK_SHIFT:
        {
            return Key_Shift;
        }
        case VK_CONTROL:
        {
            return Key_Ctrl;
        }
        case VK_MENU:
        {
            return Key_Alt;
        }
    }
    return Key_None;
}

static void win32SetMousePosition(LPARAM lParam)
{
    i32 x = (i16)LOWORD(lParam);
    i32 y = (i16)HIWORD(lParam);
    g_Input.mouse = MakeVector2((f32)x, (f32)y);
    b32 insideX = x >= 0 && x < (i32)g_Win32.width;
    b32 insideY = y >= 0 && y < (i32)g_Win32.height;
    g_Input.mouseInWindow = insideX && insideY;
}

// NOTE: Button messages carry their own position. Take it, so a click is where it happened even when no
// WM_MOUSEMOVE came first (a click right after the window appears, or one made with a touch screen or a script).
static void win32MouseButton(HWND window, MouseButton button, b32 down, LPARAM lParam)
{
    win32SetMousePosition(lParam);
    b32 anyDownBefore = 0;
    for (u32 i = 0; i < MouseButton_Count; i += 1)
    {
        anyDownBefore |= g_Input.mouseButtons[i].down;
    }
    inpButton(&g_Input.mouseButtons[button], down);
    b32 anyDownAfter = 0;
    for (u32 i = 0; i < MouseButton_Count; i += 1)
    {
        anyDownAfter |= g_Input.mouseButtons[i].down;
    }

    // NOTE: Capture keeps mouse messages coming while a drag leaves the window, and delivers the release.
    if (!anyDownBefore && anyDownAfter)
    {
        SetCapture(window);
    }
    else if (anyDownBefore && !anyDownAfter && GetCapture() == window)
    {
        ReleaseCapture();
    }
    g_Win32.dirty = 1;
}

// NOTE: Runs the updates that are due and renders when anything changed. Returns 0 when the device is lost
// and can't be rebuilt, after telling the user.
static b32 win32RunFrame(b32* rendered)
{
    *rendered = 0;
    f64 now = sysGetSeconds();
    g_Win32.lag += now - g_Win32.lastTime;
    g_Win32.lastTime = now;
    if (g_Win32.lag > MAX_UPDATE_LAG)
    {
        g_Win32.lag = MAX_UPDATE_LAG;
    }

    // NOTE: Input while idle runs one update now; leaving it for the next tick would sleep through it. Idle time
    // isn't replayed, which matters in the modal size loop, where nothing resets lag between WM_SIZE messages.
    // While animating the next tick is due within UPDATE_STEP anyway, and forcing one would speed animations up.
    if (!g_Win32.animating)
    {
        if (g_Win32.dirty)
        {
            g_Win32.lag = UPDATE_STEP;
        }
        else
        {
            g_Win32.lag = 0.0;
        }
    }
    // NOTE: Any update redraws: even when it returns 0, the last update of an animation changed what's shown.
    b32 redraw = g_Win32.dirty || g_Win32.lag >= UPDATE_STEP;
    b32 visible = g_Win32.width > 0 && g_Win32.height > 0;
    g_Win32.dirty = 0;
    if (redraw && visible)
    {
        // NOTE: Before the updates, so the frame is built from the newest input and shown at the next vblank.
        rWaitForFrame();
    }
    while (g_Win32.lag >= UPDATE_STEP)
    {
        SysInput appInput = g_Input;
        b32 scriptRunning = 0;
        if (g_OverlayScriptUi)
        {
            scriptRunning = srunBeginUpdate(&g_OverlayScript, g_OverlayScriptUi, &appInput);
        }
        g_Win32.isOverlaySuspended = appIsModalOpen();
        b32 overlayAnimating = 0;
        if (!g_Win32.isOverlaySuspended)
        {
            overlayAnimating = ovlUpdate(&appInput, (f32)UPDATE_STEP);
        }
        b32 appAnimating = appUpdate(&appInput, (f32)UPDATE_STEP);
        if (!g_Win32.isOverlaySuspended)
        {
            ovlBuild();
        }
        if (g_OverlayScriptUi)
        {
            srunEndUpdate(&g_OverlayScript, &g_OverlayScriptMemory);
        }
        g_Win32.animating = appAnimating || overlayAnimating || scriptRunning;
        // NOTE: Edges go to exactly one update. With no update this pass they wait for the next one, so none is lost.
        inpEndUpdate(&g_Input);
        g_Win32.lag -= UPDATE_STEP;
    }

    if (redraw && visible)
    {
        if (!rBeginFrame(g_Win32.width, g_Win32.height, CLEAR_COLOR))
        {
            g_Win32.sizing = 0; // NOTE: The message box runs a message loop; a WM_SIZE from it must not land here again.
            LogError("Lost the Direct3D device and could not create a new one");
            MessageBoxW(g_Win32.window, L"Lost the Direct3D device and could not create a new one.", APP_NAME_W, MB_ICONERROR);
            return 0;
        }
        appRender();
        if (!g_Win32.isOverlaySuspended)
        {
            ovlRender();
        }
        if (g_OverlayScriptUi)
        {
            srunEndRender(&g_OverlayScript, &g_OverlayScriptMemory);
        }
        if (!rEndFrame())
        {
            // NOTE: The device was lost; the next rBeginFrame rebuilds it, so redraw right away.
            g_Win32.dirty = 1;
        }
        *rendered = 1;
    }
    return 1;
}

static LRESULT CALLBACK win32WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_SIZE:
        {
            g_Win32.width = LOWORD(lParam);
            g_Win32.height = HIWORD(lParam);
            g_Input.windowWidth = g_Win32.width;
            g_Input.windowHeight = g_Win32.height;
            g_Win32.dirty = 1;
            // NOTE: While the user drags the border, Windows runs its own message loop and the main loop waits
            // in DispatchMessage. Draw at the new size here, or DWM shows the last frame stretched.
            if (g_Win32.sizing)
            {
                b32 rendered;
                if (!win32RunFrame(&rendered))
                {
                    PostQuitMessage(1);
                }
            }
            return 0;
        }
        case WM_ENTERSIZEMOVE:
        {
            g_Win32.sizing = 1;
            return 0;
        }
        case WM_EXITSIZEMOVE:
        {
            g_Win32.sizing = 0;
            return 0;
        }
        case WM_DPICHANGED:
        {
            g_Input.dpiScale = (f32)HIWORD(wParam) / (f32)USER_DEFAULT_SCREEN_DPI;
            LogInfo("DPI changed to %u", (u32)HIWORD(wParam));
            RECT* suggested = (RECT*)lParam;
            SetWindowPos(window, NULL, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_PAINT:
        {
            ValidateRect(window, NULL);
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_MOUSEMOVE:
        {
            win32SetMousePosition(lParam);
            if (!g_Win32.trackingMouseLeave)
            {
                TRACKMOUSEEVENT track =
                {
                    .cbSize = sizeof(track),
                    .dwFlags = TME_LEAVE,
                    .hwndTrack = window,
                };
                g_Win32.trackingMouseLeave = TrackMouseEvent(&track);
            }
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_MOUSELEAVE:
        {
            g_Win32.trackingMouseLeave = 0;
            g_Input.mouseInWindow = 0;
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_LBUTTONDOWN:
        {
            win32MouseButton(window, MouseButton_Left, 1, lParam);
            return 0;
        }
        case WM_LBUTTONUP:
        {
            win32MouseButton(window, MouseButton_Left, 0, lParam);
            return 0;
        }
        case WM_RBUTTONDOWN:
        {
            win32MouseButton(window, MouseButton_Right, 1, lParam);
            return 0;
        }
        case WM_RBUTTONUP:
        {
            win32MouseButton(window, MouseButton_Right, 0, lParam);
            return 0;
        }
        case WM_MBUTTONDOWN:
        {
            win32MouseButton(window, MouseButton_Middle, 1, lParam);
            return 0;
        }
        case WM_MBUTTONUP:
        {
            win32MouseButton(window, MouseButton_Middle, 0, lParam);
            return 0;
        }
        case WM_CAPTURECHANGED:
        {
            // NOTE: Someone else took the capture mid-drag (a message box, alt-tab), so our button ups go elsewhere.
            if ((HWND)lParam != window)
            {
                for (u32 i = 0; i < MouseButton_Count; i += 1)
                {
                    inpButton(&g_Input.mouseButtons[i], 0);
                }
                g_Win32.dirty = 1;
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
        {
            g_Input.wheel += (f32)GET_WHEEL_DELTA_WPARAM(wParam) / (f32)WHEEL_DELTA;
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_MOUSEHWHEEL:
        {
            g_Input.wheelX += (f32)GET_WHEEL_DELTA_WPARAM(wParam) / (f32)WHEEL_DELTA;
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
        {
            Key key = win32KeyFromVk(wParam);
            if (key != Key_None)
            {
                inpButton(&g_Input.keys[key], message == WM_KEYDOWN || message == WM_SYSKEYDOWN);
                g_Win32.dirty = 1;
            }
            // NOTE: Only Alt+F4 and Alt+Space go to DefWindowProc. The rest of WM_SYSKEY* there (an Alt tap, F10)
            // enters the window menu's modal loop, which freezes the app until Esc.
            if (message == WM_SYSKEYDOWN && (wParam == VK_F4 || wParam == VK_SPACE))
            {
                break;
            }
            return 0;
        }
        case WM_CHAR:
        {
            inpChar16(&g_Input, &g_Win32.highSurrogate, (u32)wParam);
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_KILLFOCUS:
        {
            if (GetCapture() == window)
            {
                ReleaseCapture();
            }
            inpReleaseAll(&g_Input);
            g_Win32.highSurrogate = 0;
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_DESTROY:
        {
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// NOTE: librclone.dll next to the exe, never freed: the Go runtime can't unload. Without it the app runs on; nothing calls
// rclone yet.
static void win32StartRclone(MemoryStack* stack, Str8 exeDirectory)
{
    MemoryStackMark mark = mmStackGetMark(stack);
    const wchar_t* name = L"librclone.dll";
    wchar_t* path = win32ToWide(stack, exeDirectory, (u32)lstrlenW(name));
    HMODULE dll = 0;
    if (path)
    {
        lstrcatW(path, name);
        dll = LoadLibraryW(path);
    }
    if (dll)
    {
        RcloneLibrary library =
        {
            .initialize = (RcloneInitializeProc*)GetProcAddress(dll, "RcloneInitialize"),
            .rpc = (RcloneRpcProc*)GetProcAddress(dll, "RcloneRPC"),
            .freeString = (RcloneFreeStringProc*)GetProcAddress(dll, "RcloneFreeString"),
        };
        if (library.initialize && library.rpc && library.freeString)
        {
            rcInit(stack, &library, exeDirectory);
        }
        else
        {
            LogError("rclone: librclone.dll lacks the Rclone* exports");
        }
    }
    else
    {
        LogError("rclone: can't load librclone.dll (error %lu)", GetLastError());
    }
    mmStackRewind(stack, mark);
}

// NOTE: Hands the exe directory and the command line to appInit, converted to UTF-8 on a stack freed right after.
static b32 win32InitApp(void)
{
    MemoryStack stack = mmStackReserve(Megabytes(1));
    b32 ok = 0;
    wchar_t exePath[MAX_PATH * 4];
    DWORD exePathCount = GetModuleFileNameW(NULL, exePath, ArrayCount(exePath));
    int argCount = 0;
    wchar_t** wideArgs = CommandLineToArgvW(GetCommandLineW(), &argCount);
    if (stack.memory && wideArgs && exePathCount > 0 && exePathCount < ArrayCount(exePath))
    {
        // NOTE: Keep the trailing separator, so the app can append file names.
        while (exePathCount > 0 && exePath[exePathCount - 1] != L'\\' && exePath[exePathCount - 1] != L'/')
        {
            exePathCount -= 1;
        }
        Str8 exeDirectory = {0};
        u32 count = argCount > 1 ? (u32)argCount - 1 : 0;
        Str8* args = mmStackPushAligned(&stack, (count + 1) * sizeof(Str8), _Alignof(Str8));
        ok = args && win32FromWide(&stack, exePath, (int)exePathCount, &exeDirectory);
        for (u32 i = 0; ok && i < count; i += 1)
        {
            ok = win32FromWide(&stack, wideArgs[i + 1], lstrlenW(wideArgs[i + 1]), &args[i]);
        }
        if (ok)
        {
            win32StartRclone(&stack, exeDirectory);
        }
        // NOTE: Before appInit, so the overlay sees the app's first marks.
        g_MemoryScopeHooks.onMark = ovlTrackMemoryStackMark;
        g_MemoryScopeHooks.onRewind = ovlTrackMemoryStackRewind;

        Str8 overlayFlag = Str8Lit("--ui-overlay");
        b32 overlayScript = ok && count && args[0].size == overlayFlag.size &&
            memcmp(args[0].data, overlayFlag.data, overlayFlag.size) == 0;
        ok = ok && appInit(&g_SystemInfo, exeDirectory, args, overlayScript ? 0 : count, overlayScript);
        if (ok)
        {
            if (!ovlInit())
            {
                LogError("Debug overlay unavailable");
                ok = !overlayScript;
            }
            else if (overlayScript)
            {
                g_OverlayScriptMemory = mmStackReserve(Megabytes(32));
                ok = g_OverlayScriptMemory.memory != 0;
                if (ok)
                {
                    srunStart(&g_OverlayScript, &g_OverlayScriptMemory, &g_OverlayScriptMemory, exeDirectory, args + 1, count - 1);
                    g_OverlayScriptUi = ovlOpenForUiScript();
                }
            }
        }
    }
    if (wideArgs)
    {
        LocalFree(wideArgs);
    }
    sysFreePages(stack.memory);
    return ok;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prevInstance, PWSTR cmdLine, int showCmd)
{
    (void)prevInstance;
    (void)cmdLine;

    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    g_Win32.secondsPerTick = 1.0 / (f64)frequency.QuadPart;
    g_Win32.startSeconds = sysGetSeconds();
    win32InitLog();
    LogInfo("%s %s", APP_NAME, APP_VERSION);

    // NOTE: The file dialogs are COM objects, which need a single-threaded apartment on this, the window's, thread.
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    // NOTE: Before any window exists. Without it Windows bitmap-stretches the window on high-DPI monitors and text blurs.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // NOTE: A high-resolution timer sleeps accurately to the next update tick without timeBeginPeriod, which
    // would raise the timer interrupt rate for the whole time the app runs. NULL before Windows 10 1803.
    g_Win32.timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

    WNDCLASSEXW windowClass = {0};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = win32WindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(NULL, IDC_ARROW);
    windowClass.lpszClassName = APP_NAME_W L"Window";
    if (!RegisterClassExW(&windowClass))
    {
        LogError("RegisterClassExW failed: %lu", GetLastError());
        return 1;
    }

    HWND window = CreateWindowExW(0, windowClass.lpszClassName, APP_NAME_W, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, instance, NULL);
    if (!window)
    {
        LogError("CreateWindowExW failed: %lu", GetLastError());
        return 1;
    }
    g_Win32.window = window;

    // NOTE: The DPI is known only once the window sits on a monitor, so size it after creation.
    UINT dpi = GetDpiForWindow(window);
    SYSTEM_INFO info = {0};
    GetSystemInfo(&info);
    g_SystemInfo.pageSize = info.dwPageSize;
    g_Input.dpiScale = (f32)dpi / (f32)USER_DEFAULT_SCREEN_DPI;
    RECT rect =
    {
        .left = 0,
        .top = 0,
        .right = MulDiv(WINDOW_WIDTH, (int)dpi, USER_DEFAULT_SCREEN_DPI),
        .bottom = MulDiv(WINDOW_HEIGHT, (int)dpi, USER_DEFAULT_SCREEN_DPI),
    };
    AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    int windowWidth = rect.right - rect.left;
    int windowHeight = rect.bottom - rect.top;
    SetWindowPos(window, NULL, 0, 0, windowWidth, windowHeight, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    LogInfo("DPI %u, scale %.2f", dpi, g_Input.dpiScale);

    g_TextureBlocks = mmCreateBlockAllocator(RENDER_TEXTURE_BLOCK_ALLOCATION_SIZE, Gigabytes(128), g_SystemInfo.pageSize);
    if (!rInit(window, &g_TextureBlocks))
    {
        LogError("No Direct3D 11 device");
        MessageBoxW(window, L"Could not create a Direct3D 11 device, not even the WARP software renderer.", APP_NAME_W, MB_ICONERROR);
        mmReleaseBlockAllocator(&g_TextureBlocks);
        return 1;
    }
    if (!win32InitApp())
    {
        mmReleaseBlockAllocator(&g_TextureBlocks);
        return 1;
    }
    ShowWindow(window, showCmd);
    if (g_Win32.fixedSize)
    {
        // NOTE: The first ShowWindow takes the launcher's show state (start /max) whatever it is passed, so restore after.
        ShowWindow(window, SW_RESTORE);
    }

    // NOTE: Fixed-step updates, rendering only when something changed. With nothing animating the loop
    // sleeps in MsgWaitForMultipleObjectsEx until a message arrives, so an idle app uses no CPU.
    g_Win32.lastTime = sysGetSeconds();
    for (;;)
    {
        MSG message;
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
        {
            if (message.message == WM_QUIT)
            {
                mmReleaseBlockAllocator(&g_TextureBlocks);
                return (int)message.wParam;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        b32 rendered;
        if (!win32RunFrame(&rendered))
        {
            mmReleaseBlockAllocator(&g_TextureBlocks);
            return 1;
        }
        if (rendered)
        {
            continue;
        }
        if (g_Win32.animating)
        {
            // NOTE: Sleep until the next update tick, waking early for messages.
            DWORD handleCount = 0;
            DWORD timeout = (DWORD)((UPDATE_STEP - g_Win32.lag) * 1000.0 + 1.0); // NOTE: Round up so we don't wake early and spin.
            LARGE_INTEGER dueTime;
            dueTime.QuadPart = -(LONGLONG)((UPDATE_STEP - g_Win32.lag) * 1.0e7); // NOTE: Negative is relative, in 100 ns units.
            if (g_Win32.timer && SetWaitableTimer(g_Win32.timer, &dueTime, 0, NULL, NULL, FALSE))
            {
                handleCount = 1;
                timeout = INFINITE;
            }
            MsgWaitForMultipleObjectsEx(handleCount, &g_Win32.timer, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
        else
        {
            MsgWaitForMultipleObjectsEx(0, NULL, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            // NOTE: Nothing was running while asleep, so don't replay that time. What woke us set dirty if it needs an update.
            g_Win32.lastTime = sysGetSeconds();
            g_Win32.lag = 0.0;
        }
    }
}

#undef MM_SCOPE_NAME
