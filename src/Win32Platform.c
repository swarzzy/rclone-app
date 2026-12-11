#include "Base.h"
#include "Platform.h"
#include "Renderer.h"
#include "App.h"

#include <windows.h>
#include <shellapi.h>
#include <limits.h>

#define UPDATE_STEP (1.0 / 120.0)
// NOTE: Caps catch-up updates after a stall (a modal resize loop, a debugger break).
#define MAX_UPDATE_LAG (8.0 * UPDATE_STEP)
#define CLEAR_COLOR DrawColor(30, 30, 34, 255)
#define WINDOW_WIDTH 1280 // NOTE: At 96 DPI; scaled to the monitor's DPI.
#define WINDOW_HEIGHT 720

typedef struct Win32State
{
    HWND window;
    u32 width;
    u32 height;
    b32 dirty; // NOTE: The window needs a repaint (resized, uncovered, input arrived).
    b32 trackingMouseLeave;
    HANDLE timer;
    HANDLE wakeEvent;
    f64 secondsPerTick;
} Win32State;

static Win32State g_Win32;
static PlatformInput g_Input;

void* platformAllocPages(uptr size)
{
    return VirtualAlloc(0, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

void platformFreePages(void* memory)
{
    VirtualFree(memory, 0, MEM_RELEASE);
}

f64 platformGetSeconds(void)
{
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (f64)counter.QuadPart * g_Win32.secondsPerTick;
}

void platformQuit(void)
{
    PostQuitMessage(0);
}

void platformWakeMainLoop(void)
{
    SetEvent(g_Win32.wakeEvent);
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
b32 platformReadFile(MemoryStack* stack, Str8 path, Str8* data)
{
    MemoryStackMark mark = mmStackGetMark(stack);
    wchar_t* widePath = win32ToWide(stack, path, 0);
    if (!widePath)
    {
        return 0;
    }
    // NOTE: Share everything, so a file another process is writing (an rclone log) can still be read.
    HANDLE file = CreateFileW(widePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    mmStackRewind(stack, mark);
    if (file == INVALID_HANDLE_VALUE)
    {
        return 0;
    }

    b32 ok = 0;
    LARGE_INTEGER size;
    if (GetFileSizeEx(file, &size) && size.QuadPart <= 0xFFFFFFFF)
    {
        Str8 result = {0};
        result.size = (uptr)size.QuadPart;
        result.data = mmStackPushAligned(stack, result.size, 1);
        DWORD bytesRead = 0;
        if (result.size == 0 || (result.data && ReadFile(file, result.data, (DWORD)result.size, &bytesRead, NULL) && bytesRead == result.size))
        {
            *data = result;
            ok = 1;
        }
    }
    CloseHandle(file);
    if (!ok)
    {
        mmStackRewind(stack, mark);
    }
    return ok;
}

b32 platformWriteFile(MemoryStack* scratch, Str8 path, Str8 data)
{
    if (data.size > 0xFFFFFFFF)
    {
        return 0;
    }
    MemoryStackMark mark = mmStackGetMark(scratch);
    b32 ok = 0;
    wchar_t* widePath = win32ToWide(scratch, path, 0);
    wchar_t* tempPath = win32ToWide(scratch, path, 4);
    if (widePath && tempPath)
    {
        lstrcatW(tempPath, L".tmp");
        HANDLE file = CreateFileW(tempPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            b32 writeOk = (data.size == 0 || (WriteFile(file, data.data, (DWORD)data.size, &written, NULL) && written == data.size));
            // NOTE: Flush before the rename, or a power cut can leave the new name pointing at empty data.
            writeOk = writeOk && FlushFileBuffers(file);
            CloseHandle(file);
            ok = writeOk && MoveFileExW(tempPath, widePath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            if (!ok)
            {
                DeleteFileW(tempPath);
            }
        }
    }
    mmStackRewind(scratch, mark);
    return ok;
}

b32 platformListDirectory(MemoryStack* stack, Str8 path, DirEntry** first, u32* count)
{
    MemoryStackMark mark = mmStackGetMark(stack);
    wchar_t* pattern = win32ToWide(stack, path, 2);
    if (!pattern)
    {
        return 0;
    }
    if (path.size > 0 && path.data[path.size - 1] != '\\' && path.data[path.size - 1] != '/')
    {
        lstrcatW(pattern, L"\\");
    }
    lstrcatW(pattern, L"*");

    WIN32_FIND_DATAW found;
    HANDLE find = FindFirstFileExW(pattern, FindExInfoBasic, &found, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    mmStackRewind(stack, mark); // NOTE: FindNextFileW doesn't need the pattern anymore.
    if (find == INVALID_HANDLE_VALUE)
    {
        return 0;
    }

    b32 ok = 1;
    DirEntry* head = 0;
    DirEntry** tail = &head;
    u32 entryCount = 0;
    do
    {
        const wchar_t* name = found.cFileName;
        if (name[0] == L'.' && (name[1] == 0 || (name[1] == L'.' && name[2] == 0)))
        {
            continue;
        }
        DirEntry* entry = mmStackPushAligned(stack, sizeof(DirEntry), _Alignof(DirEntry));
        if (!entry || !win32FromWide(stack, name, lstrlenW(name), &entry->name))
        {
            ok = 0;
            break;
        }
        entry->next = 0;
        entry->size = ((u64)found.nFileSizeHigh << 32) | found.nFileSizeLow;
        entry->isDirectory = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        *tail = entry;
        tail = &entry->next;
        entryCount += 1;
    } while (FindNextFileW(find, &found));

    if (ok && GetLastError() != ERROR_NO_MORE_FILES)
    {
        ok = 0;
    }
    FindClose(find);

    if (!ok)
    {
        mmStackRewind(stack, mark);
        return 0;
    }
    *first = head;
    *count = entryCount;
    return 1;
}

b32 platformGetClipboardText(MemoryStack* stack, Str8* text)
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

b32 platformSetClipboardText(Str8 text)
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
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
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
        case VK_TAB: return Key_Tab;
        case VK_LEFT: return Key_Left;
        case VK_RIGHT: return Key_Right;
        case VK_UP: return Key_Up;
        case VK_DOWN: return Key_Down;
        case VK_PRIOR: return Key_PageUp;
        case VK_NEXT: return Key_PageDown;
        case VK_HOME: return Key_Home;
        case VK_END: return Key_End;
        case VK_INSERT: return Key_Insert;
        case VK_DELETE: return Key_Delete;
        case VK_BACK: return Key_Backspace;
        case VK_SPACE: return Key_Space;
        case VK_RETURN: return Key_Enter;
        case VK_ESCAPE: return Key_Escape;
        // NOTE: Left and right modifiers share one key. Releasing one while holding the other reads as up.
        case VK_SHIFT: return Key_Shift;
        case VK_CONTROL: return Key_Ctrl;
        case VK_MENU: return Key_Alt;
    }
    return Key_None;
}

static void win32MouseButton(HWND window, MouseButton button, b32 down)
{
    b32 anyDownBefore = 0;
    for (u32 i = 0; i < MouseButton_Count; i += 1)
    {
        anyDownBefore |= g_Input.mouseButtons[i].down;
    }
    inputButton(&g_Input.mouseButtons[button], down);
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
            return 0;
        }
        case WM_DPICHANGED:
        {
            g_Input.dpiScale = (f32)HIWORD(wParam) / (f32)USER_DEFAULT_SCREEN_DPI;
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
            i32 x = (i16)LOWORD(lParam);
            i32 y = (i16)HIWORD(lParam);
            g_Input.mouse = MakeVector2((f32)x, (f32)y);
            g_Input.mouseInWindow = x >= 0 && y >= 0 && x < (i32)g_Win32.width && y < (i32)g_Win32.height;
            if (!g_Win32.trackingMouseLeave)
            {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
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
        case WM_LBUTTONDOWN: win32MouseButton(window, MouseButton_Left, 1); return 0;
        case WM_LBUTTONUP: win32MouseButton(window, MouseButton_Left, 0); return 0;
        case WM_RBUTTONDOWN: win32MouseButton(window, MouseButton_Right, 1); return 0;
        case WM_RBUTTONUP: win32MouseButton(window, MouseButton_Right, 0); return 0;
        case WM_MBUTTONDOWN: win32MouseButton(window, MouseButton_Middle, 1); return 0;
        case WM_MBUTTONUP: win32MouseButton(window, MouseButton_Middle, 0); return 0;
        case WM_CAPTURECHANGED:
        {
            // NOTE: Someone else took the capture mid-drag (a message box, alt-tab), so our button ups go elsewhere.
            if ((HWND)lParam != window)
            {
                for (u32 i = 0; i < MouseButton_Count; i += 1)
                {
                    inputButton(&g_Input.mouseButtons[i], 0);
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
                inputButton(&g_Input.keys[key], message == WM_KEYDOWN || message == WM_SYSKEYDOWN);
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
            inputChar16(&g_Input, (u32)wParam);
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_KILLFOCUS:
        {
            if (GetCapture() == window)
            {
                ReleaseCapture();
            }
            inputReleaseAll(&g_Input);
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

// NOTE: Hands the exe directory and the command line to appInit, converted to UTF-8 on a stack freed right after.
static b32 win32InitApp(void)
{
    uptr size = Megabytes(1);
    MemoryStack stack = mmStackCreate(platformAllocPages(size), size);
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
        ok = ok && appInit(exeDirectory, args, count);
    }
    if (wideArgs)
    {
        LocalFree(wideArgs);
    }
    platformFreePages(stack.memory);
    return ok;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prevInstance, PWSTR cmdLine, int showCmd)
{
    (void)prevInstance;
    (void)cmdLine;

    // NOTE: Before any window exists. Without it Windows bitmap-stretches the window on high-DPI monitors and text blurs.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // NOTE: A high-resolution timer sleeps accurately to the next update tick without timeBeginPeriod, which
    // would raise the timer interrupt rate for the whole time the app runs. NULL before Windows 10 1803.
    g_Win32.timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    g_Win32.wakeEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!g_Win32.wakeEvent)
    {
        return 1;
    }

    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    g_Win32.secondsPerTick = 1.0 / (f64)frequency.QuadPart;

    WNDCLASSEXW windowClass = {0};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = win32WindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(NULL, IDC_ARROW);
    windowClass.lpszClassName = L"RcloneAppWindow";
    if (!RegisterClassExW(&windowClass))
    {
        return 1;
    }

    HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"rclone-app", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, instance, NULL);
    if (!window)
    {
        return 1;
    }
    g_Win32.window = window;

    // NOTE: The DPI is known only once the window sits on a monitor, so size it after creation.
    UINT dpi = GetDpiForWindow(window);
    g_Input.dpiScale = (f32)dpi / (f32)USER_DEFAULT_SCREEN_DPI;
    RECT rect = {0, 0, MulDiv(WINDOW_WIDTH, (int)dpi, USER_DEFAULT_SCREEN_DPI), MulDiv(WINDOW_HEIGHT, (int)dpi, USER_DEFAULT_SCREEN_DPI)};
    AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    SetWindowPos(window, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    if (!rInit(window))
    {
        MessageBoxW(window, L"Could not create a Direct3D 11 device, not even the WARP software renderer.", L"rclone-app", MB_ICONERROR);
        return 1;
    }
    if (!win32InitApp())
    {
        return 1;
    }
    ShowWindow(window, showCmd);

    // NOTE: Fixed-step updates, rendering only when something changed. With nothing animating the loop
    // sleeps in MsgWaitForMultipleObjectsEx until a message or platformWakeMainLoop arrives, so an idle app uses no CPU.
    f64 lastTime = platformGetSeconds();
    f64 lag = 0.0;
    b32 animating = 0;
    for (;;)
    {
        MSG message;
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
        {
            if (message.message == WM_QUIT)
            {
                return (int)message.wParam;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        f64 now = platformGetSeconds();
        lag += now - lastTime;
        lastTime = now;
        if (lag > MAX_UPDATE_LAG)
        {
            lag = MAX_UPDATE_LAG;
        }

        // NOTE: Input or a wake while idle runs an update now; leaving it for the next tick would sleep through it.
        // While animating the next tick is due within UPDATE_STEP anyway, and forcing one would speed animations up.
        if (g_Win32.dirty && !animating && lag < UPDATE_STEP)
        {
            lag = UPDATE_STEP;
        }
        b32 redraw = g_Win32.dirty;
        g_Win32.dirty = 0;
        while (lag >= UPDATE_STEP)
        {
            animating = appUpdate(&g_Input, (f32)UPDATE_STEP);
            // NOTE: Edges go to exactly one update. With no update this pass they wait for the next one, so none is lost.
            inputEndUpdate(&g_Input);
            redraw = 1; // NOTE: Even when it returns 0, the last update of an animation changed what's shown.
            lag -= UPDATE_STEP;
        }

        if (redraw && g_Win32.width > 0 && g_Win32.height > 0)
        {
            if (!rBeginFrame(g_Win32.width, g_Win32.height, CLEAR_COLOR))
            {
                MessageBoxW(window, L"Lost the Direct3D device and could not create a new one.", L"rclone-app", MB_ICONERROR);
                return 1;
            }
            rSubmit(appRender());
            if (!rEndFrame())
            {
                // NOTE: The device was lost; the next rBeginFrame rebuilds it, so redraw right away.
                g_Win32.dirty = 1;
            }
        }
        else if (animating)
        {
            // NOTE: Sleep until the next update tick, waking early for messages and platformWakeMainLoop.
            HANDLE handles[2] = {g_Win32.wakeEvent, g_Win32.timer};
            DWORD handleCount = 1;
            DWORD timeout = (DWORD)((UPDATE_STEP - lag) * 1000.0 + 1.0); // NOTE: Round up so we don't wake early and spin.
            LARGE_INTEGER dueTime;
            dueTime.QuadPart = -(LONGLONG)((UPDATE_STEP - lag) * 1.0e7); // NOTE: Negative is relative, in 100 ns units.
            if (g_Win32.timer && SetWaitableTimer(g_Win32.timer, &dueTime, 0, NULL, NULL, FALSE))
            {
                handleCount = 2;
                timeout = INFINITE;
            }
            MsgWaitForMultipleObjectsEx(handleCount, handles, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
        else
        {
            if (MsgWaitForMultipleObjectsEx(1, &g_Win32.wakeEvent, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0)
            {
                g_Win32.dirty = 1; // NOTE: A worker changed something the app shows.
            }
            // NOTE: Nothing was running while asleep, so don't replay that time. What woke us set dirty if it needs an update.
            lastTime = platformGetSeconds();
            lag = 0.0;
        }
    }
}
