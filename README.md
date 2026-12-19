# rclone-app

Windows-first GUI for syncing local folders with an S3 remote, built on rclone. C17, one executable. Code style and layer rules: [STYLE.md](STYLE.md).

## Architecture

- **UI**: custom immediate mode, like Dear ImGui. Documented at the top of `src/Ui.h`.
- **Rendering**: Direct3D 11 behind a small render API (draw lists in, pixels out), so OpenGL or Metal can replace it later. The renderer copies every texture's pixels into its own blocks (`TextureStore.c`, shared by the backend and the tests): callers free theirs right after `rCreateTexture`, and a lost device is rebuilt from the copy.
- **rclone**: librclone (Go, built as a C shared library), loaded by the platform layer at startup; calls go through rclone's rc API. The app doesn't call it yet: the file list is [mocked](#mock-file-list).
- **Main loop**: game-style update/render loop; when idle it renders only on change and otherwise sleeps.
- **Debug overlay**: F1 toggles it. Movable, resizable window: frame and render counters, permanent and frame stack treemaps with selectable scopes, the last app frame's widget hierarchy, every live texture with a preview. Own UI, draw list and embedded ProggyForever font.
- **Memory**: no `malloc`; `VirtualAlloc` pages carved by the allocators in `src/Memory.h`. Rules: STYLE.md, Memory and strings.
- **Dependencies**: none outside the repo; third-party source vendored in `ext/`.
- **Build**: no third-party build system; a small C# program (`src/build/`) drives `cl.exe` or llvm-mingw clang.

## Build

Needs the .NET 10 SDK and Visual Studio 2022 (or Build Tools) with the C++ workload. Outside a developer prompt, `build.bat` finds `cl.exe` through `vswhere`.

`build.bat [debug|release] [tests] [msvc|clang]`, debug and msvc by default. `tests` builds the unit tests and runs them, instead of the app.

- Output: `build/rclone-app-<mode>/`: `rclone-app.exe` (the app), `playground.exe` (the UI framework's test screen: every widget, no rclone), `s3-fake-server.exe`; with `tests`, `rclone-app-tests.exe`.
- The build program calls the compiler once per target and always rebuilds everything. A new source file goes into its task in `src/build/Build.cs`.

### Clang (llvm-mingw)

Setup: unzip `llvm-mingw-<version>-ucrt-x86_64.zip` from the [llvm-mingw releases](https://github.com/mstorsjo/llvm-mingw/releases) anywhere; add its `bin` folder to PATH. VS is still needed for `fxc` (shaders). Output: `build/rclone-app-<mode>-clang/`, with a PDB, so cdb and VS debug it like the cl build. The exe needs only system DLLs (compiler-rt linked in, UCRT from Windows 10+).

### librclone

`librclone/librclone.dll`: rclone built as a C library with S3, local, memory and `serve s3`. Committed through Git LFS (clone with LFS installed); the build copies it next to the exe.

Rebuild, on Windows or Linux: `dotnet run --file librclone/BuildRclone.cs`. Needs `x86_64-w64-mingw32-clang` on PATH from any clang mingw-w64 toolchain (MSYS2 CLANG64, or llvm-mingw as above). The script downloads pinned Go into `build/temp/librclone` and cross-builds the Windows DLL. The rclone version is the one `librclone/go.mod` requires; Go checks every module download against sum.golang.org, so there is no go.sum. To update rclone: change the version in `go.mod`, run the script, then fix the version in `src/tests/RcloneTests.c`.

## Tests

### Unit tests

`build.bat tests` builds `rclone-app-tests.exe` next to the app and runs it; a failing test fails the script. One line per test and per failed check, in VS's jumpable `file(line)` form:

```
FAIL BaseArrayCount C:\code\rclone-app\src\tests/BaseTests.c(6): ArrayCount(a) == 8, got 7 != 8
2 passed, 1 failed
```

- `rclone-app-tests.exe <filter>` runs the tests whose name contains the filter.
- One `src/tests/<Module>Tests.c` per tested module. UI logic runs headlessly with renderer and platform stubs; the renderer stub keeps textures in the real texture store, emptied before each test.
- Each remote test that writes to disk creates and removes its own directory and config beside the test exe.
- The librclone test lists an in-process S3 server over loopback, anonymous, with in-memory objects from `src/tests/S3Fixture.txt` ([fixture format](#fixture-format)).
- Never use a function pointer as a test's identity: the link's `/OPT:REF` folds identical functions to one address.

To add a test:

1. Write `Test(Name) { ... }` in a file under `src/tests/`, using `Expect(cond)`, `ExpectEq(a, b)` (integers, prints both values) and `Require(cond)` (stops the test). See `src/tests/BaseTests.c`.
2. Include that file, and the `.c` files it tests, in `src/tests/TestMain.c`.
3. Add `TestEntry(Name)` to `g_Tests` there. Forgetting it is a build error (a `_Static_assert` counts the `Test()`s), so no test is skipped silently.

### UI test channel

`<exe> [--ui-overlay] --ui-script <file> --ui-dump <file> [--ui-timeout <seconds>]` runs a script of commands (click, drag, key, expect, wait, shot, ...) against the widgets and writes the widget tree as text. Exit: 0 pass, 1 failed check or error, 2 bad script or `--ui-timeout` hit. Commands and format: `src/UiScript.h`; example: `src/tests/ui/Playground.txt`.

- `playground.exe` and `rclone-app.exe` take the same flags.
- `--ui-overlay`, first: opens the debug overlay and aims the script and dump at its widgets.
- Under a script, `rclone-app.exe` uses `remote-test.conf`, `remotes-test.ini` and `app-test.ini` beside the exe and leaves `remote.conf`, `remotes.ini` and `app.ini` alone. With stdout redirected, a file click logs e.g. `clicked fake-bucket/a&b.txt`.
- The build writes `remote-test.conf` and `TestRemote/Files.virtual_dir` beside the executables, for app scripts and FileIndex tests. The fixture has `fake-bucket/` with `sub/deep`, `many` (300 files) and `huge` (10,050).

### UI test scripts

Run each from the repository root (shot paths such as `build/debug-overlay-stats.png` are relative to the working directory): `build/rclone-app-<mode>/<exe> [--ui-overlay] --ui-script src/tests/ui/<script> --ui-dump build/ui-dump.txt`.

| Script | Exe | Checks |
| --- | --- | --- |
| `App.txt` | `rclone-app.exe` | the file index root of the mocked remote |
| `FileList.txt` | `rclone-app.exe` | loading, navigation, sorting, a zero-byte file named `0 B`, the 10,000 cap |
| `RemoteSetup.txt` | `rclone-app.exe` | from an empty remote list: add, edit, select, delete; both INI files via `expect-file`; ends empty |
| `Playground.txt` | `playground.exe` | every playground widget |
| `Text.txt` | `playground.exe` | text alignment, line height, letter spacing, box width, markup |
| `TextField.txt` | `playground.exe` | text fields: typing, editing keys, selection, clipboard, password, multiline |
| `DebugOverlay.txt` | `playground.exe --ui-overlay` | the debug overlay |
| `DeviceLoss.txt` | `playground.exe` | GPU drop rebuilds the device; then `cmp build/device-before.png build/device-after.png` must succeed |

## App

### Remotes

- The Remote dropdown selects a saved remote. Add remote and Edit remote open a centered modal panel that dims the app and blocks background input; the debug overlay is suspended meanwhile. Delete remote is inside Edit remote.
- Endpoint is required. A blank Name becomes e.g. Remote 1. Secret starts masked; Show reveals it. Test connection is disabled.
- Two UTF-8 INI files beside the exe. `remotes.ini`: a section per remote, named after it: `endpoint`, `region`, `access_key_id`, `secret` (plain text), `bucket`. `app.ini`: `[app]` `selected` = the selected name; missing at startup, the first remote is selected. Up to 16 remotes.

### rclone library config

`rclone-app.exe` starts rclone with `rclone.conf` next to the exe (never the user's own rclone config), remote named `s3`. Write the gitignored config by hand:

```
[s3]
type = s3
provider = IDrive
access_key_id = ...
secret_access_key = ...
endpoint = ...
region = ...
```

### Mock file list

For now the file list's remote is a local directory, set in a UTF-8 `remote.conf` next to `rclone-app.exe`:

```
C:\data\my remote
0.3
```

- Line one: the root path, without quotes; relative paths start at the exe directory. Line two (optional): delay in seconds (default `0.3`, `0` for none). Each listing reads the config again.
- The root's own files and directories appear at `s3:`. Opening `a/b` lists `<root>/a/b` with disk sizes and last-write times.
- Any `*.virtual_dir` file in the root replaces the whole tree with its [fixture](#fixture-format); all its files have the modified time Unix `1765000000`.
- A missing config or root, an unreadable directory or a bad fixture line fails the listing.
- Click a directory to open it, `..` to go up. Click Size, Modified or Name to sort, directories first. The [file index](src/FileIndex.h) keeps up to 10,000 entries.

### Fake S3 server

`s3-fake-server.exe <fixture> <port>` serves a [fixture](src/tests/S3Fixture.txt) from memory, anonymously, until killed. Point rclone at it with:

```
[s3]
type = s3
provider = Other
env_auth = false
endpoint = http://127.0.0.1:<port>
```

### Fixture format

UTF-8 text, one line per object or group of objects (LF or CRLF), no comments or blank lines:

```
<size> [<name>=<value> ...] <bucket>/<path>
5 fixture-bucket/a&b.txt
40 fixture-bucket/sub/café.bin
3 count=12 fixture-bucket/many/file{n}.txt
```

- `size`: decimal bytes, up to 4294967295. Each object holds that many zero bytes.
- Then optional `name=value` fields, one space apart. A word with `=` before any `/` is a field (bucket names can't hold `=`). An unknown name is an error, so new fields can be added later.
- `count=N` (1 to 1000000): N objects from one line; every `{n}` in the path becomes 1 to N (`file1.txt` ... `file12.txt`). Needs `{n}` after the bucket.
- Last, the key: the bucket up to the first `/`, the rest is the object path (`/` makes folders, spaces allowed). Neither part empty.
- Buckets are created on first use. A line is at most 509 bytes, line break excluded. A bad line stops the load with its line number.
