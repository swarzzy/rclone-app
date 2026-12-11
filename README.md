# rclone-app

Windows-first GUI for syncing local folders with an S3 remote, built on rclone. Written in C17, ships as one executable.

Code style: [STYLE.md](STYLE.md).

## Architecture

- **UI**: custom immediate-mode UI (in the spirit of Dear ImGui). A widget is a function call that draws and returns what happened.
- **Rendering**: Direct3D 11 behind a small render API (draw lists in, pixels out), so an OpenGL or Metal backend can replace it later. One backend per build.
- **rclone**: librclone (Go, built as a C shared library) loaded at runtime with `LoadLibrary`/`GetProcAddress`.
- **Main loop**: game-style update/render loop, throttled when idle: render only when something changed, otherwise sleep until the next tick.
- **Memory**: no `malloc`. Pages come from `VirtualAlloc` and are carved by stacks, arenas and pools.
- **Dependencies**: none outside the repo. Third-party code is vendored as source in `ext/`.
- **Build**: no third-party build system; a small C# program drives `cl.exe`, or llvm-mingw clang (see below).

Planned: a text-based UI test channel. Each frame the app can dump its widget tree (id, type, label, rect, state) to a text file, and read commands (click, type, key, step frames, dump) that become synthetic input on a widget by id.

## Build

Needs the .NET 10 SDK and Visual Studio 2022 (or Build Tools) with the C++ workload. The clang build below uses VS only for `fxc` from the Windows SDK.

```
build.bat                debug build
build.bat release        release build
build.bat tests          build the unit tests and run them
build.bat release tests  same, release build
```

Output goes to `build/rclone-app-<mode>/rclone-app.exe`. `build.bat` finds `cl.exe` through `vswhere` when it is not run from a developer prompt.

Add `clang` to any of these to build with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) instead of `cl.exe` (`msvc` is the default). Unzip a `ucrt-x86_64` release and put its `bin` on PATH; the build calls `x86_64-w64-mingw32-clang`. Shaders still compile with `fxc`, so the Windows SDK is still needed for the app. Output goes to `build/rclone-app-<mode>-clang/`, with a PDB, so cdb and Visual Studio debug it the same way. The exe links compiler-rt statically and uses the system UCRT, so it needs only system DLLs.

The build program (`src/build/`) calls the compiler once per target and always rebuilds everything. To add a source file, add it to the task in `src/build/Build.cs`.

## Tests

Unit tests cover pure logic only (parsing, sync state, strings, memory). Platform, rclone and UI code stay out of them; UI is tested through the planned text dump channel.

`build.bat tests` builds `rclone-app-tests.exe` next to the app and runs it. The build's exit code is the runner's, so a failing test fails the script. The runner prints one line per test and one per failed check, in the `file(line)` form Visual Studio can jump to:

```
FAIL BaseArrayCount C:\code\rclone-app\src\tests/BaseTests.c(6): ArrayCount(a) == 8, got 7 != 8
2 passed, 1 failed
```

Run a subset with `rclone-app-tests.exe <filter>`: it runs the tests whose name contains the filter.

To add tests:

1. Write `Test(Name) { ... }` in a file under `src/tests/`, using `Expect(cond)`, `ExpectEq(a, b)` (integers, prints both values) and `Require(cond)` (stops the test). See `src/tests/BaseTests.c`.
2. Include that file, and the `.c` files it tests, in `src/tests/TestMain.c`.
3. Add `TestEntry(Name)` to `g_Tests` there. Forgetting this is a build error (a `_Static_assert` compares the list with the number of `Test()`s), so a test is never skipped silently.
