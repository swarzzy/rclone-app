# rclone-app

Windows-first GUI for syncing local folders with an S3 remote, built on rclone. C17, one executable. Code style and layer rules: [STYLE.md](STYLE.md).

## Architecture

- **UI**: custom immediate mode, in the spirit of Dear ImGui. Documented at the top of `src/Ui.h`.
- **Rendering**: Direct3D 11 behind a small render API (draw lists in, pixels out), so OpenGL or Metal can replace it later.
- **rclone**: librclone (Go, built as a C shared library), loaded by the platform layer at startup; calls go through rclone's rc API.
- **Main loop**: game-style update/render loop; when idle it renders only on change and otherwise sleeps.
- **Memory**: no `malloc`; `VirtualAlloc` pages carved by stacks, arenas and pools.
- **Dependencies**: none outside the repo; third-party source is vendored in `ext/`.
- **Build**: no third-party build system; a small C# program drives `cl.exe` or llvm-mingw clang.

UI test channel: `playground.exe --ui-script <file> --ui-dump <file>` runs a script of commands (click, drag, key, expect, wait, shot, ...) against the widgets, writes the widget tree as text, and exits 0 on pass, 1 on a failed check or error, 2 on a bad script or when the run hits `--ui-timeout`. Commands and format are in `src/UiScript.h`; `src/tests/ui/Playground.txt` is the example. `playground.exe` is the UI framework's test screen (every widget, no rclone); `rclone-app.exe` is the real app. Both take the same flags; `src/tests/ui/App.txt` runs the real app.

## Remote

`rclone-app.exe` browses the remote named `s3` one directory at a time in `rclone.conf` next to the exe (never the user's own rclone config). Click a directory to open it and `..` to go up. The current path appears above the list. The Name and Size headers sort the list (a second click flips it); directories stay first. A directory shows at most 10,000 rows, then a row with how many more there are.

Every listed directory stays in an index in RAM for the app's run. Opening one shows its rows from the index at once, if it was listed before, while a new listing refreshes them; leaving a directory stops its listing. Write the gitignored config by hand:

```
[s3]
type = s3
provider = IDrive
access_key_id = ...
secret_access_key = ...
endpoint = s3.eu-west-4.idrivee2.com
region = eu-west-4
```

Without it, or with bad keys, the window shows rclone's error. For a test without S3, `type = local` makes `s3:` list the folder the app was started in. `src/tests/ui/FileList.txt` needs that, started in the build folder: it hovers and clicks `rclone-app.exe`; with stdout redirected the log shows `clicked rclone-app.exe`.

For a fake S3, `s3-fake-server.exe <fixture> <port> [delayMs]` (built next to the app) serves a [fixture](src/tests/S3Fixture.txt) from memory, anonymously, until killed. Point the app at it with:

```
[s3]
type = s3
provider = Other
env_auth = false
endpoint = http://127.0.0.1:<port>
```

With `delayMs`, rclone serves on `port + 1` and a proxy on `port` waits that long before it forwards each request, for a slow listing.

`src/tests/ui/FakeS3.txt` checks navigation through the buckets and prefixes in `S3Fixture.txt`; `FakeS3Slow.txt` the same fixture with a 1000 ms delay (loading, `..` while loading, the index). `FakeS3List.txt` needs [`S3ListFixture.txt`](src/tests/S3ListFixture.txt) (22,006 objects, about 30 s to seed): sorting, and directories of 10,000 and 12,000 files.

### Fixture format

A UTF-8 text file, one line per object or group of objects (LF or CRLF), no comments or blank lines:

```
<size> [<name>=<value> ...] <bucket>/<path>
5 fixture-bucket/a&b.txt
40 fixture-bucket/sub/café.bin
3 count=12 fixture-bucket/many/file{n}.txt
```

- `size`: decimal bytes, up to 4294967295. Each object holds that many zero bytes.
- Then optional `name=value` fields, one space apart. A word with `=` before any `/` is a field (bucket names can't hold `=`). An unknown name is an error, so new fields can be added later.
- `count=N` (1 to 1000000): N objects from one line. Every `{n}` in the path becomes 1 to N (`file1.txt` ... `file12.txt`). Needs `{n}` after the bucket.
- Last, the key: the bucket up to the first `/`, the rest is the object path (`/` makes folders, spaces allowed). Neither part empty.
- Buckets are created on first use. A line is at most 509 bytes, line break excluded. A bad line stops the load with its line number.

## Build

Needs the .NET 10 SDK and Visual Studio 2022 (or Build Tools) with the C++ workload.

```
build.bat                debug build
build.bat release        release build
build.bat tests          build the unit tests and run them
build.bat release tests  same, release build
```

Output: `build/rclone-app-<mode>/rclone-app.exe` and `playground.exe`. Outside a developer prompt, `build.bat` finds `cl.exe` through `vswhere`.

### Clang (llvm-mingw)

Add `clang` to any command above, e.g. `build.bat release clang` (`msvc` is the default). Setup: unzip `llvm-mingw-<version>-ucrt-x86_64.zip` from the [llvm-mingw releases](https://github.com/mstorsjo/llvm-mingw/releases) anywhere and add its `bin` folder to PATH. VS is still needed for `fxc` (shaders).

Output: `build/rclone-app-<mode>-clang/`, with a PDB, so cdb and VS debug it like the cl build. The exe needs only system DLLs (compiler-rt linked in, UCRT from Windows 10+).

The build program (`src/build/`) calls the compiler once per target and always rebuilds everything. A new source file goes into its task in `src/build/Build.cs`.

### librclone

`librclone/librclone.dll` is rclone built as a C library with S3, local, memory, and `serve s3`. It is committed through Git LFS (clone with LFS installed); the build copies it next to the exe, and the platform layer loads it at startup. To rebuild:

```
dotnet run --file librclone/BuildRclone.cs
```

The script runs on Windows or Linux. It needs `x86_64-w64-mingw32-clang` on PATH from any clang mingw-w64 toolchain (MSYS2 CLANG64, or llvm-mingw as for the clang build above), downloads pinned Go into `build/temp/librclone` and cross-builds the Windows DLL. The rclone version is the one `librclone/go.mod` requires; Go checks every module download against sum.golang.org, so there is no go.sum. To update rclone, change the version in `go.mod`, run the script, then fix the version in `src/tests/RcloneTests.c`.

## Tests

Unit tests cover pure logic (parsing, sync state, strings, memory), plus one test that loads librclone.dll and checks its version and paths. Platform and UI code stay out. UI is tested through the UI test channel above.

The librclone test lists an in-process S3 server over loopback with anonymous access and in-memory objects.
Its [fixture](src/tests/S3Fixture.txt) is in the [fixture format](#fixture-format).

`build.bat tests` builds `rclone-app-tests.exe` next to the app and runs it; a failing test fails the script. One line per test and per failed check, in the `file(line)` form VS jumps to:

```
FAIL BaseArrayCount C:\code\rclone-app\src\tests/BaseTests.c(6): ArrayCount(a) == 8, got 7 != 8
2 passed, 1 failed
```

`rclone-app-tests.exe <filter>` runs the tests whose name contains the filter.

To add tests:

1. Write `Test(Name) { ... }` in a file under `src/tests/`, using `Expect(cond)`, `ExpectEq(a, b)` (integers, prints both values) and `Require(cond)` (stops the test). See `src/tests/BaseTests.c`.
2. Include that file, and the `.c` files it tests, in `src/tests/TestMain.c`.
3. Add `TestEntry(Name)` to `g_Tests` there. Forgetting it is a build error (a `_Static_assert` counts the `Test()`s), so no test is skipped silently.
