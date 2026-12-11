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
// with ids in hex, the rect in window pixels, and flags a comma list of hot, active, open, hidden, or "-". A label is cut
// at its first newline.
// Errors (a target not found) are written to the dump as "error line <n>: ..." and the script goes on.

#include "Base.h"
#include "Memory.h"
#include "Platform.h"
#include "Ui.h"

typedef struct UiScript UiScript;

// NOTE: text must outlive the script. A bad line writes "error line <n>: bad command" to the dump, and the script quits
// on its first step. Returns 0 when the stack is full.
UiScript* uiScriptCreate(MemoryStack* stack, Str8 text);
// NOTE: Call once per update before uiBegin, on a copy of the platform input: while the script runs it replaces the
// mouse with its own and adds its key presses. Returns 1 while commands are left, so the caller keeps updating.
b32 uiScriptStep(UiScript* script, UiContext* ui, SysInput* input);
// NOTE: The whole dump text when it changed since the last call, else size 0. The caller writes it to its file.
Str8 uiScriptTakeDump(UiScript* script);
// NOTE: 1 once the script ran quit or failed to parse: the caller exits.
b32 uiScriptQuit(UiScript* script);
