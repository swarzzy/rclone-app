# Debugger log

One entry per feature that was stepped through in a debugger: what was stepped, whether it helped, what it found. Kept honest, as a record of whether the step-through rule pays off.

## 2026-12-11: MinGW clang build option

Stepped through: the clang debug app and tests in cdb, using the PDB that lld writes. Line breakpoints in `wWinMain` (instance, `showCmd`, timer frequency, `secondsPerTick`) and in `appUpdate` (`dt`), the call stack down to the CRT entry, and the disassembly of `mmStackPushAligned` to see what `Assert` compiles to.

Useful: yes. The first session showed MSVC's `vcstartup` frames in the stack of what was meant to be the clang exe: the MSVC check build had overwritten it, because both toolchains wrote to the same output folder. Fixed by giving clang builds their own folder (`build/rclone-app-<mode>-clang`). Everything else was as expected: the mingw CRT calls `wWinMain` through `wmain` (`-municode`), `showCmd` is 10 and `dt` is 1/120, `Assert` compiles to `int 3`, and locals show at line breakpoints. At a breakpoint on a function's first instruction cdb shows locals as unavailable, which is normal before the prologue.

## 2026-12-11: Win32 platform layer (#4)

**Tool:** cdb with scripted line breakpoints that print locals and continue, while a Python script drove the window with SendInput/mouse_event. File IO ran in a throwaway harness that includes Win32Platform.c with renderer stubs.

**Stepped through:**
- Startup DPI sizing: `dpi = 168` on this VM (175%), `dpiScale = 1.75`, window rect 2264x1324 for a 2240x1260 client (1280x720 scaled).
- Mouse click: `inpButton` before/after, `win32MouseButton` capture decision (`anyDownBefore 0 -> anyDownAfter 1` on press, `1 -> 0` on release), mouse position in client pixels, `mouseInWindow = 1`.
- Key press and release with no update in between: at the up, the Escape key held `down = 1, pressCount = 1`, so the release landed with the press still counted. This is the case the old factory-game-2 code lost.
- WM_CHAR: `a`, `é`, and U+1F600 as a surrogate pair. `highSurrogate` held 0xD83D between the halves; the buffer at `inpEndUpdate` was `61 c3 a9 f0 9f 98 80` (7 bytes). Escape's 0x1B was dropped as a control character.
- Window close: `inpReleaseAll` ran from WM_KILLFOCUS.
- File IO: temp and final names in `sysWriteFile` (`€.txt.tmp` -> `€.txt`), stack `used` before and after `sysReadFile` (rewound to the mark on failure), directory search patterns with and without a trailing slash, clipboard text read back.

- After the review fixes, the main loop: a fast click (down and up with no update between) while idle hit the new forced-update path with `lag = 0.0025` and `dirty = 1`, and the update saw `pressCount = 1, releaseCount = 1`. Before the fix that click would have waited in the idle sleep for the next unrelated message.

**Useful?** A little. Everything behaved as intended; no bugs found. One thing seen that tests and reading had not shown: our own `ReleaseCapture` sends WM_CAPTURECHANGED, which runs the "release all mouse buttons" path once more after every click. It is harmless (an up without a down is ignored), so it stays. The unit tests and a screen-capture drag test had already covered the logic; the debugger mainly confirmed the Win32 message order matched the assumptions.

The first pass did not break in the main loop's sleep/wake paths, and that is where the independent review then found three real bugs: input arriving mid-iteration could sit unprocessed in the idle sleep, the frame after an animation stopped was never drawn, and an Alt tap froze the app in the window-menu loop. Reading the code found them, not stepping. Lesson: put breakpoints on the control flow that decides *whether* code runs (sleeps, early-outs), not only on the code that runs.

## 2026-12-11: Logger and PR 22 review changes

**Stepped through:** cdb line breakpoints in `win32InitLog` (which stdout handle it picks) and in `sysLog` (prefix and message sizes, the formatted line, the UTF-16 count, the console flag). The app was driven with posted mouse, wheel, key and WM_CHAR messages. A second run launched the app detached (no console, no std handles) and attached cdb non-invasively to read `g_Win32.logToConsole`. A throwaway harness called `sysLog` with a 3000-character message.

**Useful?** Yes, a little. No bug in the logger: the sizes matched the text, an over-long message is cut to 2046 bytes plus the newline, the detached debug build opened its own console (`logToConsole = 1`), and `é` and the emoji came out as UTF-8. One thing the step-through cleared up: mouse positions in the log were 1.75x what the test script posted. The cause was the DPI-unaware test script, whose posted coordinates Windows scales; with a DPI-aware script the positions matched exactly. Without the breakpoints showing the raw values, that would have looked like a DPI bug in the app.

## 2026-12-11: Log file and PR 22 second review

**Stepped through:** cdb breakpoints in `win32InitLog` (module path, folder length, the final `rclone-app.log` path, the file handle) and on the log-file `WriteFile` in `sysLog` (line size and text), with the app driven by posted mouse, wheel, key and WM_CHAR messages.

**Useful?** Yes. The file part was as expected: the path was the exe's folder, and a stale log was replaced. But the logged click positions did not match the posted ones (1508, 177 instead of 100, 120), and the right click reported the left button's release point. The cause: button messages carry their own position, and the code ignored it and used the last WM_MOUSEMOVE. Real mouse moves arriving between the posted messages made this visible. Fixed: button handlers now take the position from their own message. With real input a move almost always comes first, so the tests and earlier runs had not caught it.

## 2026-12-11: UI widgets and test channel (#20)

**Stepped through:** cdb breakpoints that print locals while `src/tests/ui/Demo.txt` ran through `--ui-script`: icon loading and texture slots, button click, slider drag, dropdown open and pick, scrollview wheel (outer and nested) and thumb drag, and `appUpdate`'s `changed` result.

**Useful?** No; nothing found. Every value matched the dump and the unit tests. The script made reruns cheap: the same interactions every run, no hand-driven mouse.

## 2026-12-11: Render while resizing (#27)

**Stepped through:** cdb breakpoints on the WM_SIZE frame call and in `win32Frame` (now `win32RunFrame`) while a script dragged the right border: size, dirty, lag, animating, the forced update and the render.

**Useful?** No; nothing found. The first WM_SIZE inside the size loop had the new size, dirty set, lag 0, and rendered once. The catch-up updates between WM_SIZE messages were found by the code review, not the debugger: the first hit comes right after the main loop reset lag, so it couldn't show them.

**Follow-up (frame latency 1, SCALING_NONE):** cdb breakpoints on swap chain creation and after every `rWaitForFrame` wait, during a border drag. Creation returned S_OK with a wait handle, and every wait ended signaled (no 1 s timeout), so the waits pair with Presents. The debug layer reported nothing. Useful as a check; nothing found.

## 2026-12-11: MemoryStack reserve-and-commit, permanent/frame stacks

Stepped through: the commit branch of `mmStackPushAligned` in the debug app running `Demo.txt` (cdb breakpoints printing `committed`, `end`, `commitEnd`, `size` and the caller), plus the app stacks after `appInit` and at the frame rewind. Useful: a little, as confirmation only; nothing found. Four commits in the whole run (the init args stack, `uiCreate`, an icon path on the frame stack, the 1 MB `UiScript` on the permanent stack), each rounded to the next 64 KB.

## 2026-12-11: Text rendering (#25)

**Stepped through:** cdb breakpoints printing locals in `txtAddFont` (font metrics), `txtBakeGlyph` (font picked, SDF size and offsets, shelf position), `txtBreakLines` (each line's range, width, size, spaces, wrap) and `txtDraw`, while the demo ran a short `--ui-script`.

**Useful?** A little; nothing found. It confirmed what the tests can't see: CJK falls through Segoe UI Symbol to YaHei (font 2), spaces bake no bitmap, the tag sizes reach the lines scaled by DPI (22 × 1.75 = 38.5), and the first frame uploads the atlas once. The D3D11 "live object" warnings at exit were already there before this change.

## 2026-12-11: Fonts prewarming (#31)

**Stepped through:** cdb breakpoints in the `txtPrewarm` loop, at the end of `txtBakeGlyph` (size, atlas spot, fits) and in `txtEndFrame`, while the debug app ran `Demo.txt`.

**Useful?** A little, as confirmation; nothing found. The loop ran 0x20..0x7E once and stopped (95 glyphs, no overflow, atlas up to y 43), the first frame baked only the demo's 24 non-ASCII glyphs and no ASCII, and the atlas was uploaded once.

## 2026-12-11: UI test channel checks, locators, shot (#24)

**Stepped through:** cdb one-shot breakpoints printing locals in `uiScriptCheck` (value and flags compare), `uiScriptInScope`, `uiScriptFind`'s hidden fallback, `uiEndScroll`'s container restore, `rReadPixels` after the map, `uiScriptShotDone` and the script's end, while the debug app ran `Demo.txt`.

**Useful?** A little; no bug found. Confirmed the value compare sees "50" vs "50", the dropdown items' parent is the dropdown (0x0da0f373), the readback is 1280x720 with RowPitch 0x1400 and opaque pixels, and the shot finishes on line 38 before the script ends at command 32 of 32. One surprise: a breakpoint that stops the app (a bad command in its action) let the 60 s run timeout fire, since it is wall clock. Pass a big `--ui-timeout` when debugging a script.

## 2026-12-11: Text fields and clipboard (#32)

**Stepped through:** cdb breakpoints printing locals in `uiEditInsert` (at, written, room, tail), `uiSetClipboard`, `uiEditHitLine`'s pick, `uiEditUpDown`, the caret scroll in `uiTextField` and the script's `type`, while the debug app ran `TextField.txt`.

**Useful?** A little, as confirmation; nothing found. Inserts at the end and in the middle (tail 12) moved the right byte counts, the drag's hit-test walked x 19, -6, -31, -56 to offset 0, Up from x 45.7 picked the nearest boundary on the line above, and a single-line field never scrolled vertically. Clicks past the text's end return before the binary search, so they never reached its breakpoint.

**Again after the UTF-32 rework (PR review):** breakpoints in `uiFieldInsert`, `uiFieldHitLine`, the store after an edit and the caret scroll, on `TextField.txt`. Nothing found: character counts and UTF-8 byte counts stayed equal for the ASCII script, a mid-text insert moved a 12-character tail, and the drag's hit-test gave the same positions as the byte version.

## 2026-12-12: UTF-32 in the UI test script (#37)

**Stepped through:** cdb breakpoints in `uiScriptCreate` after the decode, `uiScriptUnescapeTyped`, the `#id` parse and the app's shot path, on a script with `type "hé€"`, a `#id` click and a shot to `build/dbg é.png`.

**Useful?** A little, as confirmation; nothing found. The script decoded to 82 characters, typed text arrived as codepoints (0x68 first), the id parsed to 0x0fe07306 as in the dump, and the shot path reached the app as 15 characters with 0xE9 at index 10, then wrote the file. One surprise: `dx file.size` fails because the 16-byte `Str8` argument is passed by reference on x64; `dx file->size` is the form to use.

## 2026-12-11: GPU drop test (#36)

**Stepped through:** cdb breakpoints in `rLoseDevice` (before and after the release), at the end of `rBeginFrame` (device, lost, width, a texture) and at the platform's lost-frame redraw, while the debug app ran `DeviceLoss.txt`.

**Useful?** Yes, before the step-through proper: tracing the call order showed the first version lost the device only after both shots, since several fixed-step updates run per drawn frame and `lose-device` finished at once. Both shots came from the old device, so the test passed even with texture re-upload broken. Fixed by making `lose-device` wait for the frame, like `shot`; the broken re-upload now fails the shot compare. After the fix: the release left a NULL device and textures with the window kept, all refcounts hit 0, `rEndFrame` reported the loss, and the next frame built a new device at a new address with all 6 textures uploaded again.

**After review:** the hook no longer releases the device; it makes Present fail with DEVICE_REMOVED so `rEndFrame` finds the loss itself. Not stepped through again (small change); two broken builds (no rebuild, no texture re-upload) both fail the test.

## 2026-12-12: librclone DLL and loader (#10)

**Stepped through:** cdb breakpoints in `rcInit` (the three procs, the `config/setpath` input) and every `rcCall` return (status, output size), on the unit test `RcloneInit`.

**Useful?** A little, as confirmation; nothing found. Procs resolve inside librclone.dll, the config path JSON has its backslashes doubled, `config/setpath` and `options/set` return 200 with 3-byte `{}` replies before `RcloneInitialize`, and an unknown method returns 404. The real bug of this change (rclone ignoring `log_file` in `options/set`, which takes the Go field name `File`) was caught by the test, not the debugger.
