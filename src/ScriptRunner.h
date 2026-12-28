#pragma once

// The --ui-script harness both exes share (rclone-app.exe, playground.exe): reads the flags, runs the script (UiScript.h)
// against the UI, writes its dump and shots, and quits with its exit code. Call order in the app:
//
//     appInit:    srunStart
//     appUpdate:  srunBeginUpdate on the input copy, uiBegin ... uiEnd, srunEndUpdate
//     appRender:  rSubmit, srunEndRender

#include "Base.h"
#include "Memory.h"
#include "Platform.h"
#include "Ui.h"
#include "UiScript.h"

typedef struct ScriptRunner
{
    UiScript* script; // NOTE: 0 without --ui-script.
    b32 isScriptRequested;
    Str8 dumpPath;
    Str8 exeDirectory;
    u32 windowWidth; // NOTE: The last update's, for shots.
    u32 windowHeight;
} ScriptRunner;

// NOTE: --ui-script <file>, --ui-dump <file> (ui-dump.txt by default), --ui-timeout <seconds> (60 by default). With a
// script the window gets a 1280x720 client area. A bad flag or an unreadable script writes the reason to the dump and
// quits with 2. Keeps what it needs on permanent; scratch is rewound.
void srunStart(ScriptRunner* runner, MemoryStack* permanent, MemoryStack* scratch, Str8 exeDirectory, Str8* args, u32 argCount);
// NOTE: Before uiBegin, on the copy of the input the UI gets: the script lays out at scale 1 and replaces the mouse and
// keys. Returns 1 while the script runs, so the app keeps updating.
b32 srunBeginUpdate(ScriptRunner* runner, UiContext* ui, SysInput* input);
// NOTE: After uiEnd: writes the dump when it changed, quits when the script ended. scratch is rewound.
void srunEndUpdate(ScriptRunner* runner, MemoryStack* scratch);
// NOTE: Under a script, in place of a native file dialog: the paths of the script's last dialog command, each joined
// to the exe's folder, UTF-8 on stack. 0 when no answer waits or it was "", a cancel.
b32 srunTakeDialogPaths(ScriptRunner* runner, MemoryStack* stack, Str8** paths, u32* pathCount);
// NOTE: Under a script, in place of sysTakeDroppedPaths: the paths of a drop command, once, made the same way.
b32 srunTakeDroppedPaths(ScriptRunner* runner, MemoryStack* stack, Str8** paths, u32* pathCount);
// NOTE: After rSubmit: writes a shot of the frame just submitted, or makes the GPU drop the script asked for.
void srunEndRender(ScriptRunner* runner, MemoryStack* scratch);
