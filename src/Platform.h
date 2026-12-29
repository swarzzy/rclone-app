#pragma once

// Platform API: the few calls app code makes into the OS layer (Win32Platform.c).
// Strings are UTF-8; the platform layer converts them for the OS.

#include "Base.h"
#include "Maths.h"
#include "Memory.h"

// Reserves address space with no memory behind it, or returns 0. Commit pages before touching them.
void* sysReservePages(uptr size);
// Backs reserved pages with zeroed, read-write memory. Returns 0 when the OS is out of memory.
b32 sysCommitPages(void* memory, uptr size);
void sysDecommitPages(void* memory, uptr size);
// Takes a pointer sysReservePages returned.
void sysFreePages(void* memory);

// Ends the main loop after the current iteration; the process exits with exitCode.
void sysQuit(i32 exitCode);
// Resizes the window so its client area is width x height pixels. Called before the window shows, it also opens
// normal, never minimized or maximized.
void sysSetWindowSize(u32 width, u32 height);

// Seconds from an arbitrary start, high resolution.
f64 sysGetSeconds(void);

typedef enum LogLevel
{
    LogLevel_Debug,
    LogLevel_Info,
    LogLevel_Error,
    LogLevel_Count
} LogLevel;

#if defined(__clang__)
#define PrintfFormat(formatIndex, argsIndex) __attribute__((format(printf, formatIndex, argsIndex)))
#else
#define PrintfFormat(formatIndex, argsIndex) // NOTE: MSVC checks printf formats only under /analyze.
#endif

// printf-style (stb_sprintf), UTF-8, one line per call, safe from any thread. Goes to rclone-app.log
// next to the exe (overwritten each run), to the console the app was started from (debug builds open
// one when there is none) and to the debugger's output. Use the macros: LogDebug compiles to nothing
// in release builds.
PrintfFormat(2, 3)
void sysLog(LogLevel level, const char* format, ...);

#if BUILD_DEBUG
#define LogDebug(...) sysLog(LogLevel_Debug, __VA_ARGS__)
#else
// NOTE: The args stay type-checked and referenced, so release builds get no unused-variable warnings.
#define LogDebug(...)                                 \
    do                                                \
    {                                                 \
        if (0)                                        \
        {                                             \
            sysLog(LogLevel_Debug, __VA_ARGS__);      \
        }                                             \
    } while (0)
#endif
#define LogInfo(...) sysLog(LogLevel_Info, __VA_ARGS__)
#define LogError(...) sysLog(LogLevel_Error, __VA_ARGS__)

typedef struct UiContext UiContext;
typedef struct DrawList DrawList;

// NOTE: For the debug overlay: the app reports its stacks, UI and draw list once per update, before it rewinds its
// frame stack, so the overlay sees the frame stack's scopes still alive at the end of the update. transferStack is 0 in an
// app without transfers.
void sysRecordAppStats(const MemoryStack* permanent, const MemoryStack* frame, const MemoryStack* transferStack, UiContext* ui,
    const DrawList* list);

typedef struct SysReadFileResult
{
    Str8 data;
    b32 wasRead;
    b32 isMissing;
} SysReadFileResult;

// Reads a whole file onto the stack. On failure, pushes nothing and reports whether the file is missing.
SysReadFileResult sysReadFile(MemoryStack* stack, Str8 path);
// Replaces the whole file. Writes a temporary file next to it and renames it over the old one,
// so a crash leaves either the old file or the new one, never half of it. scratch is rewound.
b32 sysWriteFile(MemoryStack* scratch, Str8 path, Str8 data);

typedef struct SysFileInfo
{
    b32 doesExist; // NOTE: A file is there; a folder isn't one.
    b32 isFolder; // NOTE: A folder is there.
    uptr size; // NOTE: Bytes.
    i64 modifiedTime100ns; // NOTE: Unix time in 100 ns, as fine as NTFS keeps it.
} SysFileInfo;

// path is absolute, of any length. Zeroed when nothing is there. scratch is rewound.
SysFileInfo sysGetFileInfo(MemoryStack* scratch, Str8 path);

// Native file dialogs over the app's window. Each blocks until it closes and returns 0 when the user cancels. The paths
// are absolute; they and some scratch space go on stack.
// NOTE: The save dialog doesn't ask about an existing file: the caller does.
b32 sysShowSaveDialog(MemoryStack* stack, Str8 fileName, Str8* path);
// NOTE: One or more files.
b32 sysShowOpenFilesDialog(MemoryStack* stack, Str8** paths, u32* pathCount);
b32 sysShowFolderDialog(MemoryStack* stack, Str8* path);

// Whether files can be dropped on the window; off at first. While off, the cursor over it shows "not allowed".
void sysSetDropAllowed(b32 isAllowed);
// The files and folders of the last drop, once. Returns 0 when there was none. The absolute paths and some scratch space go
// on stack.
b32 sysTakeDroppedPaths(MemoryStack* stack, Str8** paths, u32* pathCount);

// Returns 0 when the clipboard is busy or holds no text. Empty text is an empty string.
b32 sysGetClipboardText(MemoryStack* stack, Str8* text);
b32 sysSetClipboardText(Str8 text);

// Input, collected by the platform layer and handed to appUpdate.

typedef enum Key
{
    Key_None,
    Key_Tab,
    Key_Left,
    Key_Right,
    Key_Up,
    Key_Down,
    Key_PageUp,
    Key_PageDown,
    Key_Home,
    Key_End,
    Key_Insert,
    Key_Delete,
    Key_Backspace,
    Key_Space,
    Key_Enter,
    Key_Escape,
    Key_Shift,
    Key_Ctrl,
    Key_Alt,
    Key_A, // NOTE: Key_A..Key_Z and Key_F1..Key_F12 are contiguous.
    Key_C = Key_A + 2, // NOTE: The letters the text field shortcuts use.
    Key_V = Key_A + 21,
    Key_X = Key_A + 23,
    Key_Z = Key_A + 25,
    Key_F1,
    Key_F12 = Key_F1 + 11,
    Key_Count
} Key;

typedef enum MouseButton
{
    MouseButton_Left,
    MouseButton_Right,
    MouseButton_Middle,
    MouseButton_Count
} MouseButton;

// The counts are the edges since the last update, so a press and release that both land between
// two updates still show up: isDown = 0, pressCount = 1, releaseCount = 1.
typedef struct ButtonState
{
    b32 isDown;
    u32 pressCount; // NOTE: Includes keyboard auto-repeat.
    u32 repeatCount; // NOTE: The auto-repeat presses among pressCount.
    u32 releaseCount;
} ButtonState;

#define SYS_INPUT_TEXT_CHARS 64

// NOTE: Constants of the machine, known before appInit.
typedef struct SysInfo
{
    uptr pageSize;
} SysInfo;

typedef struct SysInput
{
    ButtonState keys[Key_Count];
    ButtonState mouseButtons[MouseButton_Count];
    u32 windowWidth; // NOTE: Client-area size in pixels.
    u32 windowHeight;
    Vector2 mouse; // NOTE: Client-area pixels. Can be outside the window while a mouse button is held.
    b32 isMouseInWindow;
    f32 wheel; // NOTE: In notches. Positive is away from the user.
    f32 wheelX; // NOTE: Positive is to the right.
    f32 dpiScale; // NOTE: 1.0 at 96 DPI. Sizes are physical pixels; the app scales its layout by this.
    u32 text[SYS_INPUT_TEXT_CHARS]; // NOTE: Typed text, UTF-32, control characters removed (they arrive as keys).
    u32 textLength;
} SysInput;

// NOTE: Keys for app code (Input.c). Down: held now. Pressed: went down this update, auto-repeat not counted, for
// toggles. Press count: presses this update with auto-repeat, for keys that act again while held (Backspace, arrows).
b32 sysGetKeyDown(const SysInput* input, Key key);
b32 sysGetKeyPressed(const SysInput* input, Key key);
u32 sysGetKeyPressCount(const SysInput* input, Key key);

// A single writer, shared with readers. Open creates a missing file.
typedef struct SysFile
{
    void* handle;
    uptr size;
} SysFile;

SysFile sysOpenFile(MemoryStack* scratch, Str8 path);
// Zeroes the file. Does nothing for one that isn't open.
void sysCloseFile(SysFile* file);
b32 sysReadAt(SysFile file, uptr offset, void* data, uptr size);
// Overwrites bytes the file already has.
b32 sysWriteAt(SysFile file, uptr offset, Str8 data);
b32 sysAppendFile(SysFile* file, Str8 data);
b32 sysTruncateFile(SysFile* file, uptr size);

// Encrypts text for the current Windows user on this PC (DPAPI) into one line of base64; the same text gives a different
// result each time. Return 0 on empty text, and unprotect also when the text is damaged or another user or PC made it.
// The result and some scratch space go on stack.
b32 sysProtectText(MemoryStack* stack, Str8 text, Str8* protectedText);
b32 sysUnprotectText(MemoryStack* stack, Str8 protectedText, Str8* text);
