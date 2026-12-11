# Debugger log

One entry per feature that was stepped through in a debugger: what was stepped, whether it helped, what it found. Kept honest, as a record of whether the step-through rule pays off.

## 2026-12-11: MinGW clang build option

Stepped through: the clang debug app and tests in cdb, using the PDB that lld writes. Line breakpoints in `wWinMain` (instance, `showCmd`, timer frequency, `secondsPerTick`) and in `appUpdate` (`dt`), the call stack down to the CRT entry, and the disassembly of `mmStackPushAligned` to see what `Assert` compiles to.

Useful: yes. The first session showed MSVC's `vcstartup` frames in the stack of what was meant to be the clang exe: the MSVC check build had overwritten it, because both toolchains wrote to the same output folder. Fixed by giving clang builds their own folder (`build/rclone-app-<mode>-clang`). Everything else was as expected: the mingw CRT calls `wWinMain` through `wmain` (`-municode`), `showCmd` is 10 and `dt` is 1/120, `Assert` compiles to `int 3`, and locals show at line breakpoints. At a breakpoint on a function's first instruction cdb shows locals as unavailable, which is normal before the prologue.

## 2026-12-11: Win32 platform layer (#4)

**Tool:** cdb with scripted line breakpoints that print locals and continue, while a Python script drove the window with SendInput/mouse_event. File IO ran in a throwaway harness that includes Win32Platform.c with renderer stubs.

**Stepped through:**
- Startup DPI sizing: `dpi = 168` on this VM (175%), `dpiScale = 1.75`, window rect 2264x1324 for a 2240x1260 client (1280x720 scaled).
- Mouse click: `inputButton` before/after, `win32MouseButton` capture decision (`anyDownBefore 0 -> anyDownAfter 1` on press, `1 -> 0` on release), mouse position in client pixels, `mouseInWindow = 1`.
- Key press and release with no update in between: at the up, the Escape key held `down = 1, pressCount = 1`, so the release landed with the press still counted. This is the case the old factory-game-2 code lost.
- WM_CHAR: `a`, `é`, and U+1F600 as a surrogate pair. `highSurrogate` held 0xD83D between the halves; the buffer at `inputEndUpdate` was `61 c3 a9 f0 9f 98 80` (7 bytes). Escape's 0x1B was dropped as a control character.
- Window close: `inputReleaseAll` ran from WM_KILLFOCUS.
- File IO: temp and final names in `platformWriteFile` (`€.txt.tmp` -> `€.txt`), stack `used` before and after `platformReadFile` (rewound to the mark on failure), directory search patterns with and without a trailing slash, clipboard text read back.

- After the review fixes, the main loop: a fast click (down and up with no update between) while idle hit the new forced-update path with `lag = 0.0025` and `dirty = 1`, and the update saw `pressCount = 1, releaseCount = 1`. Before the fix that click would have waited in the idle sleep for the next unrelated message.

**Useful?** A little. Everything behaved as intended; no bugs found. One thing seen that tests and reading had not shown: our own `ReleaseCapture` sends WM_CAPTURECHANGED, which runs the "release all mouse buttons" path once more after every click. It is harmless (an up without a down is ignored), so it stays. The unit tests and a screen-capture drag test had already covered the logic; the debugger mainly confirmed the Win32 message order matched the assumptions.

The first pass did not break in the main loop's sleep/wake paths, and that is where the independent review then found three real bugs: input arriving mid-iteration could sit unprocessed in the idle sleep, the frame after an animation stopped was never drawn, and an Alt tap froze the app in the window-menu loop. Reading the code found them, not stepping. Lesson: put breakpoints on the control flow that decides *whether* code runs (sleeps, early-outs), not only on the code that runs.
