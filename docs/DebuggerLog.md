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

**Tool:** cdb on the debug build with scripted breakpoints that print locals and continue, while the app ran `src/tests/ui/Demo.txt` through the new `--ui-script` channel, so every stop was a real widget interaction rather than a hand-driven one.

**Stepped through:**
- Icon loading: `imgLoadPng` for the four 20x20 PNGs (`channels = 4`, `size = 0x640`, scratch at 0x1dc0 bytes during decode and rewound after), and `rCreateTexture` handing out slots 1 to 4 after the built-in white texture in slot 0.
- Button click: the release check in `uiButtonWithIcon` for "Sync" and "Reset" on the press update (`down 1, pressCount 1`) and the release update (`down 0, releaseCount 1`, `hovered 1`).
- Slider drag on "Bandwidth": mouse x from 643.5 to 538.5 in 13.125 px steps (-60 units at 1.75 DPI over 8 updates), value 50 -> 25.806 in steps of about 3.02; the press at the centre left the value at 50, as the jump-to-click maths says it should.
- Dropdown: the toggle (`open 0 -> owner 0x0da0f373`), then the item press and release on "S3 bucket" (`i = 1`, item rect y 178, mouse inside it on both updates).
- Following last entry's lesson, the control flow that decides whether the idle loop keeps running: `appUpdate`'s `changed` result. It was 1 on the first frame (the scrollviews measuring their content), on the press and the click update of "Sync" (frames 4 and 5) and of "Remote" (10 and 11), and 0 otherwise, so the update after a click (where the app's new state gets drawn) always runs.
- Scrollview: the wheel going to the outer "Files" view (`-3` notches -> offset 210 of `maxOffset 952`) and later to the nested "Limits" view (`id 0x821a0f15`) instead of its parent; the scrollbar thumb drag (`grab 436.97`, `travel 510.1`, `t 0.2206 -> 0.3578`).

**Useful?** Not much this time; nothing found. Every value matched what the dump already showed and what the unit tests check. The run did confirm two things reading had left open: the nested scrollview really takes the wheel from its parent (the one-frame-late `wheelTarget` works with the scripted mouse), and the scripted click lands on the item inside the popup, outside the scrollview's clip. The test channel made the step-through cheap: one script gave the same interactions every run, so breakpoints could be adjusted and rerun without driving the mouse by hand.
