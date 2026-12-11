# Debugger log

One entry per feature that was stepped through in a debugger: what was stepped, whether it helped, what it found. Kept honest, as a record of whether the step-through rule pays off.

## 2026-12-11: MinGW clang build option

Stepped through: the clang debug app and tests in cdb, using the PDB that lld writes. Line breakpoints in `wWinMain` (instance, `showCmd`, timer frequency, `secondsPerTick`) and in `appUpdate` (`dt`), the call stack down to the CRT entry, and the disassembly of `mmStackPushAligned` to see what `Assert` compiles to.

Useful: yes. The first session showed MSVC's `vcstartup` frames in the stack of what was meant to be the clang exe: the MSVC check build had overwritten it, because both toolchains wrote to the same output folder. Fixed by giving clang builds their own folder (`build/rclone-app-<mode>-clang`). Everything else was as expected: the mingw CRT calls `wWinMain` through `wmain` (`-municode`), `showCmd` is 10 and `dt` is 1/120, `Assert` compiles to `int 3`, and locals show at line breakpoints. At a breakpoint on a function's first instruction cdb shows locals as unavailable, which is normal before the prologue.
