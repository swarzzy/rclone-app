#include "Base.h"
#include "Platform.h"
#include "Renderer.h"
#include "App.h"

#include <windows.h>

#define UPDATE_STEP (1.0 / 120.0)
// NOTE: Caps catch-up updates after a stall (a modal resize loop, a debugger break).
#define MAX_UPDATE_LAG (8.0 * UPDATE_STEP)
#define CLEAR_COLOR DrawColor(30, 30, 34, 255)

void* platformAllocPages(uptr size)
{
    return VirtualAlloc(0, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

void platformFreePages(void* memory)
{
    VirtualFree(memory, 0, MEM_RELEASE);
}

typedef struct Win32State
{
    u32 width;
    u32 height;
    b32 dirty; // NOTE: The window needs a repaint (resized, uncovered).
    HANDLE timer;
    f64 secondsPerTick;
} Win32State;

static Win32State g_Win32;
static DrawList g_DrawList;

static f64 win32GetSeconds(void)
{
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (f64)counter.QuadPart * g_Win32.secondsPerTick;
}

static LRESULT CALLBACK win32WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_SIZE:
        {
            g_Win32.width = LOWORD(lParam);
            g_Win32.height = HIWORD(lParam);
            g_Win32.dirty = 1;
            return 0;
        }
        case WM_PAINT:
        {
            ValidateRect(window, NULL);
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

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prevInstance, PWSTR cmdLine, int showCmd)
{
    (void)prevInstance;
    (void)cmdLine;

    // NOTE: A high-resolution timer sleeps accurately to the next update tick without timeBeginPeriod, which
    // would raise the timer interrupt rate for the whole time the app runs. NULL before Windows 10 1803.
    g_Win32.timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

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

    RECT rect = {0, 0, 1280, 720};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"rclone-app", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, instance, NULL);
    if (!window)
    {
        return 1;
    }

    if (!rInit(window))
    {
        MessageBoxW(window, L"Could not create a Direct3D 11 device, not even the WARP software renderer.", L"rclone-app", MB_ICONERROR);
        return 1;
    }
    ShowWindow(window, showCmd);

    // NOTE: Fixed-step updates, rendering only when something changed. With nothing animating the loop
    // sleeps in MsgWaitForMultipleObjectsEx until a message arrives, so an idle app uses no CPU.
    f64 lastTime = win32GetSeconds();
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

        f64 now = win32GetSeconds();
        lag += now - lastTime;
        lastTime = now;
        if (lag > MAX_UPDATE_LAG)
        {
            lag = MAX_UPDATE_LAG;
        }

        b32 redraw = g_Win32.dirty;
        g_Win32.dirty = 0;
        while (lag >= UPDATE_STEP)
        {
            animating = appUpdate((f32)UPDATE_STEP);
            redraw |= animating;
            lag -= UPDATE_STEP;
        }

        if (redraw && g_Win32.width > 0 && g_Win32.height > 0)
        {
            rListReset(&g_DrawList, (DrawRect){0, 0, (i32)g_Win32.width, (i32)g_Win32.height});
            appRender(&g_DrawList, g_Win32.width, g_Win32.height);
            if (!rBeginFrame(g_Win32.width, g_Win32.height, CLEAR_COLOR))
            {
                MessageBoxW(window, L"Lost the Direct3D device and could not create a new one.", L"rclone-app", MB_ICONERROR);
                return 1;
            }
            rSubmit(&g_DrawList);
            if (!rEndFrame())
            {
                // NOTE: The device was lost; the next rBeginFrame rebuilds it, so redraw right away.
                g_Win32.dirty = 1;
            }
        }
        else if (animating)
        {
            // NOTE: Sleep until the next update tick, waking early for messages.
            DWORD handleCount = 0;
            DWORD timeout = (DWORD)((UPDATE_STEP - lag) * 1000.0 + 1.0); // NOTE: Round up so we don't wake early and spin.
            LARGE_INTEGER dueTime;
            dueTime.QuadPart = -(LONGLONG)((UPDATE_STEP - lag) * 1.0e7); // NOTE: Negative is relative, in 100 ns units.
            if (g_Win32.timer && SetWaitableTimer(g_Win32.timer, &dueTime, 0, NULL, NULL, FALSE))
            {
                handleCount = 1;
                timeout = INFINITE;
            }
            MsgWaitForMultipleObjectsEx(handleCount, &g_Win32.timer, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
        else
        {
            // TODO: Also wait on an event that rclone job threads signal, once they exist.
            MsgWaitForMultipleObjectsEx(0, NULL, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            // NOTE: Nothing was running while asleep, so don't replay that time; run one update for what woke us.
            lastTime = win32GetSeconds();
            lag = UPDATE_STEP;
        }
    }
}
