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

#define UPDATE_STEP_SECONDS (1.0 / 120.0)
// NOTE: Caps catch-up updates after a stall (a window move, a debugger break).
#define MAX_UPDATE_LAG_SECONDS (8.0 * UPDATE_STEP_SECONDS)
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
    b32 isDirty; // NOTE: The window needs a repaint (resized, uncovered, input arrived).
    b32 isTrackingMouseLeave;
    b32 isSizing; // NOTE: Inside the modal move/size loop, between WM_ENTERSIZEMOVE and WM_EXITSIZEMOVE.
    b32 hasFixedSize; // NOTE: The app set the size, so the window opens at it, not minimized or maximized.
    f64 lastFrameSeconds;
    f64 lagSeconds; // NOTE: Time not yet consumed by fixed-step updates.
    b32 isAnimating;
    b32 isOverlaySuspended;
    HANDLE timer;
    HANDLE logOutput; // NOTE: Console or redirected stdout; 0 when there is neither.
    b32 shouldLogToConsole;
    HANDLE logFile; // NOTE: 0 when the exe's folder isn't writable.
    f64 secondsPerTick;
    f64 startSeconds;
    b32 isDropAllowed;
    HDROP drop; // NOTE: The last drop, until the app takes it.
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

void sysRecordAppStats(const MemoryStack* permanent, const MemoryStack* frame, const MemoryStack* transferStack, UiContext* ui,
    const DrawList* list)
{
    ovlRecordAppStats(permanent, frame, transferStack, ui, list);
}

f64 sysGetSeconds(void)
{
    LARGE_INTEGER counter = {0};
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
    SetWindowPos(g_Win32.window, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    g_Win32.hasFixedSize = 1;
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

    if (g_Win32.shouldLogToConsole)
    {
        // NOTE: WriteConsoleW prints UTF-8 text right whatever the console's code page is.
        DWORD writtenLength = 0;
        WriteConsoleW(g_Win32.logOutput, wide, (DWORD)wideCount, &writtenLength, NULL);
    }
    else if (g_Win32.logOutput)
    {
        DWORD writtenSize = 0;
        WriteFile(g_Win32.logOutput, line, (DWORD)size, &writtenSize, NULL);
    }

    if (g_Win32.logFile)
    {
        DWORD writtenSize = 0;
        WriteFile(g_Win32.logFile, line, (DWORD)size, &writtenSize, NULL);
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
        b32 hasConsole = AttachConsole(ATTACH_PARENT_PROCESS) || (BUILD_DEBUG && AllocConsole());
        if (hasConsole)
        {
            output = GetStdHandle(STD_OUTPUT_HANDLE);
        }
    }
    if (output == INVALID_HANDLE_VALUE)
    {
        output = 0;
    }

    DWORD mode = 0;
    g_Win32.logOutput = output;
    g_Win32.shouldLogToConsole = output && GetConsoleMode(output, &mode);

    // NOTE: <APP_NAME>.log next to the exe, replaced each run. Opened for appending, so lines written from
    // several threads land whole, one after another.
    wchar_t path[1024];
    DWORD length = GetModuleFileNameW(NULL, path, ArrayCount(path));
    if (length == 0 || length == ArrayCount(path))
    {
        return;
    }

    DWORD folderPathLength = length;
    while (folderPathLength > 0 && path[folderPathLength - 1] != L'\\')
    {
        folderPathLength -= 1;
    }

    const wchar_t* fileName = APP_NAME_W L".log";
    if (folderPathLength + (DWORD)lstrlenW(fileName) >= ArrayCount(path))
    {
        return;
    }
    lstrcpyW(path + folderPathLength, fileName);

    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE)
    {
        g_Win32.logFile = file;
    }
}

#undef MM_SCOPE_NAME
#include "Win32File.c"
#define MM_SCOPE_NAME "Platform"

// Pushes a UTF-8 copy of length UTF-16 units. Returns 0 when the stack is full.
static b32 win32FromWide(MemoryStack* stack, const wchar_t* wide, int length, Str8* text)
{
    Str8 result = {0};
    if (length > 0)
    {
        int size = WideCharToMultiByte(CP_UTF8, 0, wide, length, NULL, 0, NULL, NULL);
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
        WideCharToMultiByte(CP_UTF8, 0, wide, length, (char*)result.data, size, NULL, NULL);
    }

    *text = result;
    return 1;
}

b32 sysWriteFile(MemoryStack* scratch, Str8 path, Str8 data)
{
    if (data.size > UINT32_MAX)
    {
        return 0;
    }
    MemoryStackMark mark = mmStackGetMark(scratch);
    b32 isWritten = 0;

    static volatile LONG64 tempFileSequence;
    char suffix[40];
    u32 processId = GetCurrentProcessId();
    u64 sequence = (u64)InterlockedIncrement64(&tempFileSequence);
    i32 suffixSize = stbsp_snprintf(suffix, sizeof(suffix), ".%08x-%016llx.tmp",
        processId, sequence);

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
            b32 isDataWritten = 1;
            if (data.size > 0)
            {
                DWORD writtenSize = 0;
                isDataWritten = WriteFile(file, data.data, (DWORD)data.size, &writtenSize, NULL) && writtenSize == data.size;
            }
            // NOTE: Flush before the rename, or a power cut can leave the new name pointing at empty data.
            if (isDataWritten)
            {
                isDataWritten = FlushFileBuffers(file);
            }
            CloseHandle(file);
            if (isDataWritten)
            {
                isWritten = MoveFileExW(tempPath, widePath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            }
            if (!isWritten)
            {
                DeleteFileW(tempPath);
            }
        }
    }

    mmStackRewind(scratch, mark);
    return isWritten;
}

static b32 win32GetShellItemPath(MemoryStack* stack, IShellItem* item, Str8* path)
{
    wchar_t* widePath = 0;
    b32 isRead = SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &widePath)) &&
        win32FromWide(stack, widePath, lstrlenW(widePath), path);
    CoTaskMemFree(widePath);
    return isRead;
}

b32 sysShowSaveDialog(MemoryStack* stack, Str8 fileName, Str8* path)
{
    IFileSaveDialog* dialog = 0;
    HRESULT result = CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileSaveDialog, (void**)&dialog);
    if (FAILED(result))
    {
        return 0;
    }

    wchar_t* wideName = win32ToWide(stack, fileName, 0);
    if (wideName)
    {
        IFileSaveDialog_SetFileName(dialog, wideName);
    }

    FILEOPENDIALOGOPTIONS options = 0;
    b32 hasPath = 0;
    IShellItem* item = 0;
    // NOTE: No "replace it?" here: the app asks about an existing file itself, as for every transfer.
    b32 isAccepted = SUCCEEDED(IFileSaveDialog_GetOptions(dialog, &options)) &&
        SUCCEEDED(IFileSaveDialog_SetOptions(dialog, (options | FOS_FORCEFILESYSTEM) & ~FOS_OVERWRITEPROMPT)) &&
        SUCCEEDED(IFileSaveDialog_Show(dialog, g_Win32.window)) && SUCCEEDED(IFileSaveDialog_GetResult(dialog, &item));
    if (isAccepted)
    {
        hasPath = win32GetShellItemPath(stack, item, path);
        IShellItem_Release(item);
    }
    IFileSaveDialog_Release(dialog);
    return hasPath;
}

b32 sysShowOpenFilesDialog(MemoryStack* stack, Str8** paths, u32* pathCount)
{
    IFileOpenDialog* dialog = 0;
    HRESULT result = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&dialog);
    if (FAILED(result))
    {
        return 0;
    }

    FILEOPENDIALOGOPTIONS options = 0;
    b32 hasPaths = 0;
    IShellItemArray* items = 0;
    DWORD itemCount = 0;
    b32 isAccepted = SUCCEEDED(IFileOpenDialog_GetOptions(dialog, &options)) &&
        SUCCEEDED(IFileOpenDialog_SetOptions(dialog, options | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST)) &&
        SUCCEEDED(IFileOpenDialog_Show(dialog, g_Win32.window)) && SUCCEEDED(IFileOpenDialog_GetResults(dialog, &items));
    if (isAccepted)
    {
        HRESULT countResult = IShellItemArray_GetCount(items, &itemCount);
        if (SUCCEEDED(countResult))
        {
            *paths = mmStackPushAligned(stack, itemCount * sizeof(Str8), _Alignof(Str8));
            hasPaths = *paths != 0;
        }
        for (DWORD i = 0; hasPaths && i < itemCount; i += 1)
        {
            IShellItem* item = 0;
            hasPaths = SUCCEEDED(IShellItemArray_GetItemAt(items, i, &item));
            if (hasPaths)
            {
                hasPaths = win32GetShellItemPath(stack, item, &(*paths)[i]);
                IShellItem_Release(item);
            }
        }
        IShellItemArray_Release(items);
    }

    *pathCount = hasPaths ? (u32)itemCount : 0;
    IFileOpenDialog_Release(dialog);
    return hasPaths;
}

b32 sysShowFolderDialog(MemoryStack* stack, Str8* path)
{
    IFileOpenDialog* dialog = 0;
    HRESULT result = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&dialog);
    if (FAILED(result))
    {
        return 0;
    }

    FILEOPENDIALOGOPTIONS options = 0;
    b32 hasPath = 0;
    IShellItem* item = 0;
    b32 isAccepted = SUCCEEDED(IFileOpenDialog_GetOptions(dialog, &options)) &&
        SUCCEEDED(IFileOpenDialog_SetOptions(dialog, options | FOS_FORCEFILESYSTEM | FOS_PICKFOLDERS)) &&
        SUCCEEDED(IFileOpenDialog_Show(dialog, g_Win32.window)) && SUCCEEDED(IFileOpenDialog_GetResult(dialog, &item));
    if (isAccepted)
    {
        hasPath = win32GetShellItemPath(stack, item, path);
        IShellItem_Release(item);
    }

    IFileOpenDialog_Release(dialog);
    return hasPath;
}

void sysSetDropAllowed(b32 isAllowed)
{
    if (g_Win32.isDropAllowed != isAllowed)
    {
        g_Win32.isDropAllowed = isAllowed;
        DragAcceptFiles(g_Win32.window, isAllowed);
    }
}

// NOTE: Explorer gives a path of over 260 characters with short 8.3 names ("LONGNA~1.TXT"), and the file would get that name
// in S3. A path Windows can't look up stays as it is.
static b32 win32FromDroppedPath(MemoryStack* stack, const wchar_t* path, Str8* out)
{
    DWORD longPathSize = GetLongPathNameW(path, NULL, 0); // NOTE: In characters, with the terminator.
    if (!longPathSize)
    {
        return win32FromWide(stack, path, lstrlenW(path), out);
    }

    wchar_t* longPath = mmStackPushAligned(stack, longPathSize * sizeof(wchar_t), _Alignof(wchar_t));
    DWORD longPathLength = longPath ? GetLongPathNameW(path, longPath, longPathSize) : 0;
    return longPathLength && longPathLength < longPathSize && win32FromWide(stack, longPath, (int)longPathLength, out);
}

b32 sysTakeDroppedPaths(MemoryStack* stack, Str8** paths, u32* pathCount)
{
    HDROP drop = g_Win32.drop;
    if (!drop)
    {
        return 0;
    }

    g_Win32.drop = 0;
    u32 count = DragQueryFileW(drop, UINT_MAX, NULL, 0);
    *paths = mmStackPushAligned(stack, count * sizeof(Str8), _Alignof(Str8));
    b32 hasPaths = count && *paths;

    for (u32 i = 0; hasPaths && i < count; i += 1)
    {
        UINT length = DragQueryFileW(drop, i, NULL, 0);
        wchar_t* widePath = mmStackPushAligned(stack, ((uptr)length + 1) * sizeof(wchar_t), _Alignof(wchar_t));
        hasPaths = widePath != 0;
        if (hasPaths)
        {
            DragQueryFileW(drop, i, widePath, length + 1);
            hasPaths = win32FromDroppedPath(stack, widePath, &(*paths)[i]);
        }
    }
    DragFinish(drop);

    if (!hasPaths)
    {
        LogError("Couldn't read the %u dropped paths", count);
    }
    *pathCount = hasPaths ? count : 0;
    return hasPaths;
}

b32 sysGetClipboardText(MemoryStack* stack, Str8* text)
{
    b32 isOpen = OpenClipboard(g_Win32.window);
    if (!isOpen)
    {
        return 0;
    }
    b32 hasText = 0;

    HANDLE memory = GetClipboardData(CF_UNICODETEXT);
    if (memory)
    {
        const wchar_t* wide = GlobalLock(memory);
        if (wide)
        {
            // NOTE: Another process wrote this block; don't trust it to hold a NUL.
            SIZE_T maxLength = GlobalSize(memory) / sizeof(wchar_t);
            SIZE_T length = 0;
            while (length < maxLength && length < INT_MAX && wide[length])
            {
                length += 1;
            }
            hasText = win32FromWide(stack, wide, (int)length, text);
            GlobalUnlock(memory);
        }
    }

    CloseClipboard();
    return hasText;
}

b32 sysSetClipboardText(Str8 text)
{
    if (text.size > INT_MAX)
    {
        return 0;
    }
    int length = 0;
    if (text.size > 0)
    {
        length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)text.data, (int)text.size, NULL, 0);
        if (length == 0)
        {
            return 0;
        }
    }
    // NOTE: The clipboard takes ownership of a GlobalAlloc block; this is OS memory, not ours.
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)length + 1) * sizeof(wchar_t));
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
    if (length > 0)
    {
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)text.data, (int)text.size, wide, length);
    }

    wide[length] = 0;
    GlobalUnlock(memory);

    // NOTE: OpenClipboard needs our window: with NULL, EmptyClipboard leaves no owner and SetClipboardData fails.
    b32 isSet = 0;
    b32 isOpen = OpenClipboard(g_Win32.window);
    if (isOpen)
    {
        isSet = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
        CloseClipboard();
    }
    if (!isSet)
    {
        GlobalFree(memory);
    }
    return isSet;
}

static Key win32GetKeyFromVirtualKey(WPARAM virtualKey)
{
    if (virtualKey >= 'A' && virtualKey <= 'Z')
    {
        return Key_A + (Key)(virtualKey - 'A');
    }
    if (virtualKey >= VK_F1 && virtualKey <= VK_F12)
    {
        return Key_F1 + (Key)(virtualKey - VK_F1);
    }

    switch (virtualKey)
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
    b32 isInsideX = x >= 0 && x < (i32)g_Win32.width;
    b32 isInsideY = y >= 0 && y < (i32)g_Win32.height;
    g_Input.isMouseInWindow = isInsideX && isInsideY;
}

// NOTE: Button messages carry their own position. Take it, so a click is where it happened even when no
// WM_MOUSEMOVE came first (a click right after the window appears, or one made with a touch screen or a script).
static void win32SetMouseButton(HWND window, MouseButton button, b32 isDown, LPARAM lParam)
{
    win32SetMousePosition(lParam);

    b32 wasAnyDown = 0;
    for (u32 i = 0; i < MouseButton_Count; i += 1)
    {
        wasAnyDown |= g_Input.mouseButtons[i].isDown;
    }

    inpSetButton(&g_Input.mouseButtons[button], isDown);
    b32 isAnyDown = 0;
    for (u32 i = 0; i < MouseButton_Count; i += 1)
    {
        isAnyDown |= g_Input.mouseButtons[i].isDown;
    }

    // NOTE: Capture keeps mouse messages coming while a drag leaves the window, and delivers the release.
    if (!wasAnyDown && isAnyDown)
    {
        SetCapture(window);
    }
    else if (wasAnyDown && !isAnyDown && GetCapture() == window)
    {
        ReleaseCapture();
    }
    g_Win32.isDirty = 1;
}

// NOTE: Runs the updates that are due and renders when anything changed. Returns 0 when the device is lost
// and can't be rebuilt, after telling the user.
static b32 win32RunFrame(b32* wasRendered)
{
    *wasRendered = 0;
    f64 nowSeconds = sysGetSeconds();
    g_Win32.lagSeconds += nowSeconds - g_Win32.lastFrameSeconds;
    g_Win32.lastFrameSeconds = nowSeconds;
    if (g_Win32.lagSeconds > MAX_UPDATE_LAG_SECONDS)
    {
        g_Win32.lagSeconds = MAX_UPDATE_LAG_SECONDS;
    }

    // NOTE: Input while idle runs one update now; leaving it for the next tick would sleep through it. Idle time
    // isn't replayed, which matters in the modal size loop, where nothing resets lag between WM_SIZE messages.
    // While animating the next tick is due within UPDATE_STEP_SECONDS anyway, and forcing one would speed animations up.
    if (!g_Win32.isAnimating)
    {
        if (g_Win32.isDirty)
        {
            g_Win32.lagSeconds = UPDATE_STEP_SECONDS;
        }
        else
        {
            g_Win32.lagSeconds = 0.0;
        }
    }

    // NOTE: Any update redraws: even when it returns 0, the last update of an animation changed what's shown.
    b32 shouldRedraw = g_Win32.isDirty || g_Win32.lagSeconds >= UPDATE_STEP_SECONDS;
    b32 isVisible = g_Win32.width > 0 && g_Win32.height > 0;
    g_Win32.isDirty = 0;

    if (shouldRedraw && isVisible)
    {
        // NOTE: Before the updates, so the frame is built from the newest input and shown at the next vblank.
        rWaitForFrame();
    }

    while (g_Win32.lagSeconds >= UPDATE_STEP_SECONDS)
    {
        SysInput appInput = g_Input;
        b32 isScriptRunning = 0;
        if (g_OverlayScriptUi)
        {
            isScriptRunning = srunBeginUpdate(&g_OverlayScript, g_OverlayScriptUi, &appInput);
        }

        g_Win32.isOverlaySuspended = appIsModalOpen();
        b32 isOverlayAnimating = 0;
        if (!g_Win32.isOverlaySuspended)
        {
            isOverlayAnimating = ovlUpdate(&appInput, (f32)UPDATE_STEP_SECONDS);
        }
        b32 isAppAnimating = appUpdate(&appInput, (f32)UPDATE_STEP_SECONDS);
        if (!g_Win32.isOverlaySuspended)
        {
            ovlBuild();
        }
        if (g_OverlayScriptUi)
        {
            srunEndUpdate(&g_OverlayScript, &g_OverlayScriptMemory);
        }
        g_Win32.isAnimating = isAppAnimating || isOverlayAnimating || isScriptRunning;

        // NOTE: Edges go to exactly one update. With no update this pass they wait for the next one, so none is lost.
        inpEndUpdate(&g_Input);
        g_Win32.lagSeconds -= UPDATE_STEP_SECONDS;
    }

    if (shouldRedraw && isVisible)
    {
        b32 isFrameStarted = rBeginFrame(g_Win32.width, g_Win32.height, CLEAR_COLOR);
        if (!isFrameStarted)
        {
            g_Win32.isSizing = 0; // NOTE: The message box runs a message loop; a WM_SIZE from it must not land here again.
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
        b32 isFrameShown = rEndFrame();
        if (!isFrameShown)
        {
            // NOTE: The device was lost; the next rBeginFrame rebuilds it, so redraw right away.
            g_Win32.isDirty = 1;
        }
        *wasRendered = 1;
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
            g_Win32.isDirty = 1;
            // NOTE: While the user drags the border, Windows runs its own message loop and the main loop waits
            // in DispatchMessage. Draw at the new size here, or DWM shows the last frame stretched.
            if (g_Win32.isSizing)
            {
                b32 wasRendered = 0;
                b32 canContinue = win32RunFrame(&wasRendered);
                if (!canContinue)
                {
                    PostQuitMessage(1);
                }
            }
            return 0;
        }
        case WM_ENTERSIZEMOVE:
        {
            g_Win32.isSizing = 1;
            return 0;
        }
        case WM_EXITSIZEMOVE:
        {
            g_Win32.isSizing = 0;
            return 0;
        }
        case WM_DPICHANGED:
        {
            g_Input.dpiScale = (f32)HIWORD(wParam) / (f32)USER_DEFAULT_SCREEN_DPI;
            LogInfo("DPI changed to %u", (u32)HIWORD(wParam));
            RECT* suggested = (RECT*)lParam;
            SetWindowPos(window, NULL, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            g_Win32.isDirty = 1;
            return 0;
        }
        case WM_PAINT:
        {
            ValidateRect(window, NULL);
            g_Win32.isDirty = 1;
            return 0;
        }
        case WM_MOUSEMOVE:
        {
            win32SetMousePosition(lParam);
            if (!g_Win32.isTrackingMouseLeave)
            {
                TRACKMOUSEEVENT track =
                {
                    .cbSize = sizeof(track),
                    .dwFlags = TME_LEAVE,
                    .hwndTrack = window,
                };
                g_Win32.isTrackingMouseLeave = TrackMouseEvent(&track);
            }
            g_Win32.isDirty = 1;
            return 0;
        }
        case WM_MOUSELEAVE:
        {
            g_Win32.isTrackingMouseLeave = 0;
            g_Input.isMouseInWindow = 0;
            g_Win32.isDirty = 1;
            return 0;
        }
        case WM_LBUTTONDOWN:
        {
            win32SetMouseButton(window, MouseButton_Left, 1, lParam);
            return 0;
        }
        case WM_LBUTTONUP:
        {
            win32SetMouseButton(window, MouseButton_Left, 0, lParam);
            return 0;
        }
        case WM_RBUTTONDOWN:
        {
            win32SetMouseButton(window, MouseButton_Right, 1, lParam);
            return 0;
        }
        case WM_RBUTTONUP:
        {
            win32SetMouseButton(window, MouseButton_Right, 0, lParam);
            return 0;
        }
        case WM_MBUTTONDOWN:
        {
            win32SetMouseButton(window, MouseButton_Middle, 1, lParam);
            return 0;
        }
        case WM_MBUTTONUP:
        {
            win32SetMouseButton(window, MouseButton_Middle, 0, lParam);
            return 0;
        }
        case WM_CAPTURECHANGED:
        {
            // NOTE: Someone else took the capture mid-drag (a message box, alt-tab), so our button ups go elsewhere.
            if ((HWND)lParam != window)
            {
                for (u32 i = 0; i < MouseButton_Count; i += 1)
                {
                    inpSetButton(&g_Input.mouseButtons[i], 0);
                }
                g_Win32.isDirty = 1;
            }
            return 0;
        }
        case WM_DROPFILES:
        {
            if (g_Win32.drop)
            {
                DragFinish(g_Win32.drop);
            }
            g_Win32.drop = (HDROP)wParam;
            g_Win32.isDirty = 1;
            return 0;
        }
        case WM_MOUSEWHEEL:
        {
            g_Input.wheel += (f32)GET_WHEEL_DELTA_WPARAM(wParam) / (f32)WHEEL_DELTA;
            g_Win32.isDirty = 1;
            return 0;
        }
        case WM_MOUSEHWHEEL:
        {
            g_Input.wheelX += (f32)GET_WHEEL_DELTA_WPARAM(wParam) / (f32)WHEEL_DELTA;
            g_Win32.isDirty = 1;
            return 0;
        }
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
        {
            Key key = win32GetKeyFromVirtualKey(wParam);
            if (key != Key_None)
            {
                inpSetButton(&g_Input.keys[key], message == WM_KEYDOWN || message == WM_SYSKEYDOWN);
                g_Win32.isDirty = 1;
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
            inpAddChar16(&g_Input, &g_Win32.highSurrogate, (u32)wParam);
            g_Win32.isDirty = 1;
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
            g_Win32.isDirty = 1;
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
    const wchar_t* dllName = L"librclone.dll";
    u32 dllNameLength = (u32)lstrlenW(dllName);
    wchar_t* dllPath = win32ToWide(stack, exeDirectory, dllNameLength);
    HMODULE dll = 0;
    if (dllPath)
    {
        lstrcatW(dllPath, dllName);
        dll = LoadLibraryW(dllPath);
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
    b32 isStarted = 0;
    wchar_t exePath[MAX_PATH * 4];
    DWORD exePathLength = GetModuleFileNameW(NULL, exePath, ArrayCount(exePath));
    int argCount = 0;
    wchar_t* commandLine = GetCommandLineW();
    wchar_t** wideArgs = CommandLineToArgvW(commandLine, &argCount);
    if (stack.memory && wideArgs && exePathLength > 0 && exePathLength < ArrayCount(exePath))
    {
        // NOTE: Keep the trailing separator, so the app can append file names.
        while (exePathLength > 0 && exePath[exePathLength - 1] != L'\\' && exePath[exePathLength - 1] != L'/')
        {
            exePathLength -= 1;
        }

        Str8 exeDirectory = {0};
        u32 appArgCount = argCount > 1 ? (u32)argCount - 1 : 0;
        Str8* args = mmStackPushAligned(&stack, (appArgCount + 1) * sizeof(Str8), _Alignof(Str8));
        isStarted = args && win32FromWide(&stack, exePath, (int)exePathLength, &exeDirectory);
        for (u32 i = 0; isStarted && i < appArgCount; i += 1)
        {
            int wideArgLength = lstrlenW(wideArgs[i + 1]);
            isStarted = win32FromWide(&stack, wideArgs[i + 1], wideArgLength, &args[i]);
        }
        if (isStarted)
        {
            win32StartRclone(&stack, exeDirectory);
        }

        // NOTE: Before appInit, so the overlay sees the app's first marks.
        g_MemoryScopeHooks.onMark = ovlTrackMemoryStackMark;
        g_MemoryScopeHooks.onRewind = ovlTrackMemoryStackRewind;

        Str8 overlayFlag = Str8Lit("--ui-overlay");
        b32 isOverlayScript = isStarted && appArgCount && args[0].size == overlayFlag.size &&
            memcmp(args[0].data, overlayFlag.data, overlayFlag.size) == 0;
        u32 passedArgCount = isOverlayScript ? 0 : appArgCount;
        isStarted = isStarted && appInit(&g_SystemInfo, exeDirectory, args, passedArgCount, isOverlayScript);
        if (isStarted)
        {
            b32 hasOverlay = ovlInit();
            if (!hasOverlay)
            {
                LogError("Debug overlay unavailable");
                isStarted = !isOverlayScript;
            }
            else if (isOverlayScript)
            {
                g_OverlayScriptMemory = mmStackReserve(Megabytes(32));
                isStarted = g_OverlayScriptMemory.memory != 0;
                if (isStarted)
                {
                    srunStart(&g_OverlayScript, &g_OverlayScriptMemory, &g_OverlayScriptMemory, exeDirectory,
                        args + 1, appArgCount - 1);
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
    return isStarted;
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
    b32 hasRenderer = rInit(window, &g_TextureBlocks);
    if (!hasRenderer)
    {
        LogError("No Direct3D 11 device");
        MessageBoxW(window, L"Could not create a Direct3D 11 device, not even the WARP software renderer.", APP_NAME_W, MB_ICONERROR);
        mmReleaseBlockAllocator(&g_TextureBlocks);
        return 1;
    }

    b32 isAppStarted = win32InitApp();
    if (!isAppStarted)
    {
        mmReleaseBlockAllocator(&g_TextureBlocks);
        return 1;
    }

    ShowWindow(window, showCmd);
    if (g_Win32.hasFixedSize)
    {
        // NOTE: The first ShowWindow takes the launcher's show state (start /max) whatever it is passed, so restore after.
        ShowWindow(window, SW_RESTORE);
    }

    // NOTE: Fixed-step updates, rendering only when something changed. With nothing animating the loop
    // sleeps in MsgWaitForMultipleObjectsEx until a message arrives, so an idle app uses no CPU.
    g_Win32.lastFrameSeconds = sysGetSeconds();
    for (;;)
    {
        MSG message = {0};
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

        b32 wasRendered = 0;
        b32 canContinue = win32RunFrame(&wasRendered);
        if (!canContinue)
        {
            mmReleaseBlockAllocator(&g_TextureBlocks);
            return 1;
        }
        if (wasRendered)
        {
            continue;
        }

        if (g_Win32.isAnimating)
        {
            // NOTE: Sleep until the next update tick, waking early for messages.
            // NOTE: The wait takes milliseconds, rounded up so we don't wake early and spin; the timer takes 100 ns units,
            // negative for a relative time.
            f64 sleepSeconds = UPDATE_STEP_SECONDS - g_Win32.lagSeconds;
            DWORD handleCount = 0;
            DWORD timeoutMs = (DWORD)(sleepSeconds * 1000.0 + 1.0);
            LARGE_INTEGER dueTime = {0};
            dueTime.QuadPart = -(LONGLONG)(sleepSeconds * 1.0e7);
            b32 hasTimer = g_Win32.timer && SetWaitableTimer(g_Win32.timer, &dueTime, 0, NULL, NULL, FALSE);
            if (hasTimer)
            {
                handleCount = 1;
                timeoutMs = INFINITE;
            }
            MsgWaitForMultipleObjectsEx(handleCount, &g_Win32.timer, timeoutMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
        else
        {
            MsgWaitForMultipleObjectsEx(0, NULL, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

            // NOTE: Nothing was running while asleep, so don't replay that time. What woke us set isDirty if it needs an update.
            g_Win32.lastFrameSeconds = sysGetSeconds();
            g_Win32.lagSeconds = 0.0;
        }
    }
}

#undef MM_SCOPE_NAME
