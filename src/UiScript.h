#pragma once

// UI test channel (#8): a script drives the UI with synthetic input aimed at widgets' last-frame rects, and the
// widget dump writes one line per widget so tests read the UI as text instead of screenshots.
//
// Script, one command per line, # starts a comment. A target is a widget label ("quoted" if it has spaces; the
// first widget with that label wins) or #id with the hex id from the dump.
//
//     click <target>              move there, press, release: 3 updates
//     drag <target> <dx> <dy>     press at the centre, move by dx, dy (96-DPI units) over 8 updates, release
//     scroll <target> <notches>   wheel over the target; positive scrolls up
//     key <name>                  press for one update: escape, enter, tab, space, up, down, left, right, a..z
//     frames <n>                  let n updates pass
//     dump                        append the last finished frame's widgets to the dump text
//     quit                        exit the app
//
// Dump: a "frame <n>" line, then per widget
//
//     <id> <parent> <type> "<label>" <x> <y> <w> <h> <flags> <value>
//
// with ids in hex, the rect in window pixels, and flags a comma list of hot, active, open, hidden, or "-".
// Errors (a target not found) are written to the dump as "error line <n>: ..." and the script goes on.

#include "Base.h"
#include "Platform.h"
#include "Ui.h"

#define UI_SCRIPT_MAX_COMMANDS 1024
#define UI_SCRIPT_DUMP_BYTES Megabytes(1)
#define UI_SCRIPT_DRAG_STEPS 8

typedef enum UiCommandType
{
    UiCommandType_Click,
    UiCommandType_Drag,
    UiCommandType_Scroll,
    UiCommandType_Key,
    UiCommandType_Frames,
    UiCommandType_Dump,
    UiCommandType_Quit,
    UiCommandType_Count
} UiCommandType;

typedef struct UiCommand
{
    UiCommandType type;
    u32 line;
    Str8 target; // NOTE: Points into the script text.
    u32 targetId; // NOTE: Set for a #id target, 0 for a label.
    f32 x; // NOTE: drag dx, scroll notches.
    f32 y;
    Key key;
    u32 count;
} UiCommand;

typedef struct UiScript
{
    UiCommand commands[UI_SCRIPT_MAX_COMMANDS];
    u32 commandCount;
    u32 index;
    u32 step; // NOTE: Updates the current command has run.
    Vector2 mouse;
    Vector2 dragStep;
    ButtonState left;
    f32 wheel;
    b32 quit;
    b32 dumpChanged; // NOTE: The caller writes dump to its file and clears this.
    u8 dump[UI_SCRIPT_DUMP_BYTES];
    uptr dumpSize;
} UiScript;

// NOTE: The commands point into text, which must outlive the script. On a bad line returns 0 and sets errorLine.
b32 uiScriptParse(UiScript* script, Str8 text, u32* errorLine);
// NOTE: Call once per update before uiBegin, on a copy of the platform input: while the script runs it replaces the
// mouse with its own and adds its key presses. Returns 1 while commands are left, so the caller keeps updating.
b32 uiScriptStep(UiScript* script, UiContext* ui, PlatformInput* input);
