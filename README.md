# rclone-app

Windows-first GUI for syncing local folders with an S3 remote, built on rclone. C17, one executable. Code style and layer rules: [STYLE.md](STYLE.md).

## Architecture

- **UI**: custom immediate mode, in the spirit of Dear ImGui. Documented at the top of `src/Ui.h`.
- **Rendering**: Direct3D 11 behind a small render API (draw lists in, pixels out), so OpenGL or Metal can replace it later. The renderer copies every texture's pixels into its own blocks (`TextureStore.c`, shared by the backend and the tests), so callers free theirs right after `rCreateTexture` and a lost device is rebuilt from the copy.
- **rclone**: librclone (Go, built as a C shared library), loaded by the platform layer at startup; calls go through rclone's rc API.
- **Main loop**: game-style update/render loop; when idle it renders only on change and otherwise sleeps.
- **Debug overlay** toggles with F1. Its movable, resizable window shows frame and render counters, permanent and frame stack treemaps with selectable scopes, the last app frame's widget hierarchy, and every live texture with a preview. It uses its own UI, draw list and embedded ProggyForever font.
- **Memory**: no `malloc`; `VirtualAlloc` pages carved by stacks, arenas and pools. Each file sets its subsystem with `MM_SCOPE_NAME`. Use `mmStackGetMark` for small allocations and `mmStackGetMarkNamed` above roughly 1 KB. The platform forwards marks to the debug overlay.
- **Dependencies**: none outside the repo; third-party source is vendored in `ext/`.
- **Build**: no third-party build system; a small C# program drives `cl.exe` or llvm-mingw clang.

UI test channel: `playground.exe --ui-script <file> --ui-dump <file>` runs a script of commands (click, drag, key, expect, wait, shot, ...) against the widgets, writes the widget tree as text, and exits 0 on pass, 1 on a failed check or error, 2 on a bad script or when the run hits `--ui-timeout`. Commands and format are in `src/UiScript.h`; `src/tests/ui/Playground.txt` is the example. `playground.exe` is the UI framework's test screen (every widget, no rclone); `rclone-app.exe` is the real app. Both take the same flags. `src/tests/ui/App.txt` runs the real app. Put `--ui-overlay` first to open the debug overlay and direct the script and dump to its widgets. `src/tests/ui/DebugOverlay.txt` exercises it over the playground.

## Remotes

Use the Remote dropdown to select a saved remote. Add remote and Edit remote open a centered modal panel that dims
the app and blocks background input. Delete remote is available inside Edit remote. The debug overlay is suspended
while the panel is open.
Endpoint is required. A blank Name gets a name such as Remote 1. The Secret field starts masked and Show reveals it.
Test connection is disabled.

The app keeps two UTF-8 INI files beside the exe. `remotes.ini` has one section per remote, with the remote name as the
section header and the keys `endpoint`, `region`, `access_key_id`, `secret`, and `bucket`. The secret is stored in
plain text. In `app.ini`, the `[app]` section stores the selected name under `selected`. If that name is missing on
startup, the app selects the first remote. The app supports up to 16 remotes.

### Browsing

The file list shows the selected remote, listed through rclone: Name, Date modified, Type and Size, folders first, with
folder and file icons. Its root is the remote's bucket, or the bucket list when Bucket is empty; switching, saving or
deleting a remote reopens the root. Click a folder to open it, `..` to go up (it works while a listing loads), a column
header to sort by it and again to flip, Refresh to list the open folder again. The status line says `Loading...`,
`N entries` or `Listing failed`; a failed listing shows rclone's error in the list with Retry and Edit remote. Dates are
S3's LastModified, in UTC. Every folder holds a zero-byte `.dir` object so it stays when empty; listings hide it. The
[file index](src/FileIndex.h) keeps up to 10,000 entries.

### Transfers

Click selects a file, Ctrl+click adds or removes one, Shift+click selects a range; the status line shows the count and
size. Download... saves one selected file through the Save dialog, or several into the folder the folder dialog picks.
Upload... sends the files picked in the Open dialog into the open folder, plus a `.dir` when the folder has none (from
the zero-byte `dir-marker` written beside the exe), and lists the folder again when the uploads end. A target that
exists (a local file, or a name in the open folder's listing) asks Overwrite / Skip / Cancel all first, with "Apply to
remaining" when more exist; nothing starts until every one is answered.

The [transfer queue](src/Transfer.h) runs each file as its own rclone `operations/copyfile` job (`_async`), at most 4 at
a time, polling `job/status` and the job's `core/stats` bytes every 0.2 s. The bar at the bottom shows how many run and
wait, the bytes of every listed transfer and the Transfers... button. The Transfers window lists each file with its
target, progress, bytes and state (queued, running, done, failed with rclone's error, canceled), Cancel or Retry, and
Clear finished / Cancel all. Folder transfers and drag and drop are not done yet.

rclone gets the remote's settings as a JSON object in each rc call (provider Other), so it needs no remote in a config
file. It still starts with `rclone.conf` next to the exe, never the user's own rclone config, and logs to `rclone.log`.

### Fake S3 server

For a fake S3, `s3-fake-server.exe <fixture> <port> [delayMs]` (built next to the app) serves a
[fixture](src/tests/S3Fixture.txt) from memory, anonymously, until killed. Add a remote with endpoint
`http://127.0.0.1:<port>` and empty keys. With `delayMs`, a relay in front of rclone's `serve s3` holds each request
that long, so listings stay loading for a while. It locks its exe and `librclone.dll`, so a build next to it fails:
run it from a copy of the build folder.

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

Unit tests cover INI parsing and writing, strings, memory, the texture store, remote listings, the file index and the transfer queue. UI logic runs headlessly with renderer and platform stubs; the renderer stub keeps textures in the real texture store, emptied before each test.

Unit tests that list a remote run on the rclone stub in `src/tests/RemoteFileSourceTests.c`: an in-process `RcloneRPC`
that answers `operations/list`, `operations/copyfile`, `core/stats`, `job/status` and `job/stop` in rclone's reply
shapes, with error and slow-job injection; `src/tests/TransferTests.c` runs the transfer queue on it. `src/tests/ui/FileList.txt` runs the real app on the delayed fake server over `UiFixture.txt`, which the
build writes beside the exe: copy the build folder, start `s3-fake-server.exe UiFixture.txt 8091 300` in the copy and
wait for its "Serving" line (seeding 10,359 objects takes about a minute). The script adds the remote itself and checks
browsing, `..` while loading, sorting, the 10,000 cap, switching remote and a failed listing. Run app scripts with `rclone-app.exe --ui-script <script> --ui-dump
<output-file>`. App scripts use
`remotes-test.ini` and `app-test.ini` beside the exe. `src/tests/ui/RemoteSetup.txt` starts with an empty remote list,
adds, edits, selects and deletes remotes, checks both files with `expect-file`, and leaves the list empty.
`src/tests/ui/Transfers.txt` runs on its own fake server: in another fresh copy of the build folder, start
`s3-fake-server.exe TransferFixture.txt 8092 300`. Under a script the app takes file dialog answers from the script's
`dialog` command instead of showing the dialogs (`src/UiScript.h`).

Run UI scripts from the repository root with the executable and flags in each script's header. Screenshot paths
such as `build/debug-overlay-stats.png` are relative to the working directory.

The librclone test lists an in-process S3 server over loopback with anonymous access and in-memory objects.
Its [fixture](src/tests/S3Fixture.txt) is in the [fixture format](#fixture-format).

`build.bat tests` builds `rclone-app-tests.exe` next to the app and runs it; a failing test fails the script. One line per test and per failed check, in the `file(line)` form VS jumps to:

```
FAIL BaseArrayCount C:\code\rclone-app\src\tests/BaseTests.c(6): ArrayCount(a) == 8, got 7 != 8
2 passed, 1 failed
```

`rclone-app-tests.exe <filter>` runs the tests whose name contains the filter. Never use a function pointer as a test's identity: release links with `/OPT:REF`, which folds identical functions to one address.

To add tests:

1. Write `Test(Name) { ... }` in a file under `src/tests/`, using `Expect(cond)`, `ExpectEq(a, b)` (integers, prints both values) and `Require(cond)` (stops the test). See `src/tests/BaseTests.c`.
2. Include that file, and the `.c` files it tests, in `src/tests/TestMain.c`.
3. Add `TestEntry(Name)` to `g_Tests` there. Forgetting it is a build error (a `_Static_assert` counts the `Test()`s), so no test is skipped silently.
