# rclone-app

Windows-first GUI for syncing local folders with an S3 remote, built on rclone. Written in C17, ships as one executable.

Code style: [STYLE.md](STYLE.md).

## Architecture

- **UI**: custom immediate-mode UI (in the spirit of Dear ImGui). A widget is a function call that draws and returns what happened.
- **Rendering**: Direct3D 11 behind a small render API (draw lists in, pixels out), so an OpenGL or Metal backend can replace it later. One backend per build.
- **rclone**: librclone (Go, built as a C shared library), loaded by the platform layer at startup; calls go through rclone's rc API.
- **Main loop**: game-style update/render loop, throttled when idle: render only when something changed, otherwise sleep until the next tick.
- **Memory**: no `malloc`. Pages come from `VirtualAlloc` and are carved by stacks, arenas and pools.
- **Dependencies**: none outside the repo. Third-party code is vendored as source in `ext/`.
- **Build**: no third-party build system; a small C# program drives `cl.exe`, or llvm-mingw clang (see below).

UI test channel: `rclone-app.exe --ui-script <file> --ui-dump <file>` runs a script of commands (click, drag, key, expect, wait, shot, ...) against the widgets, writes the widget tree as text, and exits 0 on pass, 1 on a failed check or error, 2 on a bad script or when the run hits `--ui-timeout`. Commands and format are in `src/UiScript.h`; `src/tests/ui/Demo.txt` is the example.

## Build

Needs the .NET 10 SDK and Visual Studio 2022 (or Build Tools) with the C++ workload. The clang build below uses VS only for `fxc` from the Windows SDK.

```
build.bat                debug build
build.bat release        release build
build.bat tests          build the unit tests and run them
build.bat release tests  same, release build
```

Output goes to `build/rclone-app-<mode>/rclone-app.exe`. `build.bat` finds `cl.exe` through `vswhere` when it is not run from a developer prompt.

### Clang (llvm-mingw)

Add `clang` to any command above to build with clang instead of `cl.exe`, e.g. `build.bat release clang`. `msvc` is the default. One-time setup:

1. Download `llvm-mingw-<version>-ucrt-x86_64.zip` from the [llvm-mingw releases](https://github.com/mstorsjo/llvm-mingw/releases) and unzip it anywhere, e.g. `C:\llvm-mingw`.
2. Add its `bin` folder (e.g. `C:\llvm-mingw\bin`) to PATH. The build calls `x86_64-w64-mingw32-clang` from there.

Visual Studio is still needed: `build.bat` still sets up the VS environment, because shaders compile with `fxc` from the Windows SDK. Output goes to `build/rclone-app-<mode>-clang/` with a PDB, so cdb and Visual Studio debug it like the cl build. The exe needs only system DLLs: compiler-rt is linked in, and the CRT is the UCRT that ships with Windows 10+.

The build program (`src/build/`) calls the compiler once per target and always rebuilds everything. To add a source file, add it to the task in `src/build/Build.cs`.

### librclone

`librclone/librclone.dll` is rclone built as a C library, with only the S3 and local backends. It is committed through Git LFS (clone with LFS installed); the build copies it next to the exe, and the platform layer loads it at startup. Rebuild it only to update rclone:

```
dotnet run --file librclone/BuildRclone.cs
```

The script runs on Windows or Linux. It needs `x86_64-w64-mingw32-clang` on PATH from any clang mingw-w64 toolchain (MSYS2 CLANG64, or llvm-mingw as for the clang build above), downloads pinned Go into `build/temp/librclone` and cross-builds the Windows DLL. The rclone version is the one `librclone/go.mod` requires; Go checks every module download against sum.golang.org, so there is no go.sum. To update rclone, change the version in `go.mod`, run the script, then fix the version in `src/tests/RcloneTests.c`.

## Tests

Unit tests cover pure logic (parsing, sync state, strings, memory), plus one test that loads librclone.dll and checks its version and paths. Platform and UI code stay out of them; UI is tested through the UI test channel.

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
