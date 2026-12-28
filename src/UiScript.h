#pragma once

// UI test channel (#8, #24): a script drives the UI with synthetic input aimed at widgets' last-frame rects, checks
// widgets, and the dump writes one line per widget, so tests read the UI as text. The run ends by itself and the app
// exits with its code, so an agent or a CI job can run scripts unattended.
//
//     playground.exe --ui-script <file> [--ui-dump <file>] [--ui-timeout <seconds, 60 by default>]
//
// Under --ui-script the app lays out at scale 1 in a 1280x720 window, so rects and values match on any monitor.
//
// Script, one command per line, # starts a comment. A target is a widget label ("quoted" if it has spaces), a path
// "Files/Open" (a widget labeled Open inside a scrollview or dropdown labeled Files, at any depth), either with [n]
// for the n-th match counting from 0, or #id with the hex id from the dump. Without [n] the first visible match wins,
// else the first hidden one. A label with a / in it, or ending in [n], can only be targeted by #id.
//
//     click <target> [<modifiers>]         move there, press, release: 3 updates; modifiers held throughout, joined with
//                                          +: ctrl, shift, alt ("click a.txt ctrl")
//     drag <target> <dx> <dy>              press at the center, move by dx, dy (96-DPI units) over 8 updates, release
//     scroll <target> <notches>            wheel over the target; positive scrolls up
//     key <name>                           press for one update: f1, escape, enter, tab, space, up, down, left, right, home,
//                                          end, backspace, delete, a..z; with modifiers held: ctrl+a, ctrl+shift+left
//     type "<text>"                        type the text in one update (at most 64 characters; \n types a newline,
//                                          which real input sends as the Enter key)
//     frames <n>                           let n updates pass
//     dump                                 append the last finished frame's widgets to the dump
//     expect <target> <check>              fail unless the check holds on the last finished frame
//     wait <target> <check> [seconds]      re-check every update until it holds; fail after the timeout (5 s default,
//                                          wall clock, so it also covers real jobs)
//     expect-file <file> "<text>"          compare the whole UTF-8 file beside the exe, using the text escapes below
//     expect-file-without <file> "<text>"  fail when the file can't be read or has the text anywhere in it
//     shot <file.png>                      write the next frame as drawn to a PNG
//     dialog "<paths>"                     the next native file dialog the app opens returns these instead of showing:
//                                          one path per line (\n), relative to the exe's folder; "" cancels it
//     drop "<paths>"                       files and folders dropped on the window; paths as in dialog
//     lose-device                          make the next frame's Present fail with DEVICE_REMOVED, as a GPU drop does;
//                                          the app must build a new device (DeviceLoss.txt)
//
// A check is one of: present, absent, value <number> (compared as the dump prints it), flags <list> (a comma list of
// flag names that must be set, !name for must be clear: "open,!hot"), text "<text>" (a text field or label/value row).
// An action takes effect in the frame after it, so check it with wait, or with expect after "frames 1".
//
// In a quoted string, \n is a newline and a \ before any other character is that character: \" and \\. type and text
// undo these escapes; a target is matched as written.
//
// Dump: each command is traced as "> line <n>: <the line>" before it runs. dump writes a "frame <n>" line, then per
// widget
//
//     <id> <parent> <type> "<label>" <x> <y> <w> <h> <flags> <value>
//
// with ids in hex, parent the id of the container around it (0 at the top level), the rect in window pixels, and flags a
// comma list of hot, active, open, hidden, focused, or "-". A label is cut at its first newline. A text field or
// label/value row (types "field" and "value") has its text in place of the value, quoted with the escapes above; a
// password field's is one star per character.
//
// The run stops at the first failure: "fail line <n>: expected <check>, got <what was there>" and the widget's line, or
// "error line <n>: ..." for a target that isn't on screen or a shot that can't be written. The last line is "end pass"
// or "end fail", so a cut-off dump shows. Exit code: 0 pass, 1 failure or error, 2 bad script or run timeout.

#include "Base.h"
#include "Memory.h"
#include "Platform.h"
#include "Ui.h"

typedef struct UiScript UiScript;

// NOTE: file is the script as read (UTF-8); it is decoded to UTF-32 on stack, and the dump is written back as UTF-8. A
// bad line writes "error line <n>: bad command" to the dump and ends the run with exit code 2. timeoutSeconds is
// the whole run's limit. Returns 0 when the stack is full.
UiScript* uiScriptCreate(MemoryStack* stack, Str8 file, f64 timeoutSeconds);
// NOTE: Call once per update before uiBegin, on a copy of the platform input, with the clock (sysGetSeconds): while the
// script runs it replaces the mouse with its own and adds its key presses. Returns 1 while it runs, so the caller keeps
// updating.
b32 uiScriptStep(UiScript* script, UiContext* ui, SysInput* input, f64 nowSeconds);
// NOTE: The whole dump text when it changed since the last call, else size 0. The caller writes it to its file.
Str8 uiScriptTakeDump(UiScript* script);
// NOTE: The file a shot command wants the frame just built written to, once, else size 0. The caller writes it when it
// draws that frame, then calls uiScriptFinishShot; the script waits until then.
Str32 uiScriptTakeShot(UiScript* script);
void uiScriptFinishShot(UiScript* script, b32 wasWritten);
Str32 uiScriptTakeFileCheck(UiScript* script);
void uiScriptFinishFileCheck(UiScript* script, b32 wasRead, Str32 contents);
// NOTE: 1 once after a dialog command: the answer it set, unescaped, on stack. 0 when none is waiting.
b32 uiScriptTakeDialogAnswer(UiScript* script, MemoryStack* stack, Str32* answer);
// NOTE: 1 once after a drop command, like uiScriptTakeDialogAnswer.
b32 uiScriptTakeDrop(UiScript* script, MemoryStack* stack, Str32* paths);
// NOTE: 1 once after a lose-device command: the caller calls rLoseDevice after it submits the frame it draws.
b32 uiScriptTakeDeviceLoss(UiScript* script);
// NOTE: -1 while running, then the code the caller exits with.
i32 uiScriptGetExitCode(UiScript* script);
