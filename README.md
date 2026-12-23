# rclone-app

Windows-first GUI for syncing local folders with an S3 remote, built on rclone. C17, one executable. Code style and layer rules: [STYLE.md](STYLE.md).

## Architecture

- **UI**: custom immediate mode, like Dear ImGui. Documented at the top of `src/Ui.h`.
- **Rendering**: Direct3D 11 behind a small render API (draw lists in, pixels out), so OpenGL or Metal can replace it later. The renderer copies every texture's pixels into its own blocks (`TextureStore.c`, shared by the backend and the tests): callers free theirs right after `rCreateTexture`, and a lost device is rebuilt from the copy.
- **rclone**: librclone (Go, built as a C shared library), loaded by the platform layer at startup; calls go through rclone's rc API.
- **Main loop**: game-style update/render loop; when idle it renders only on change and otherwise sleeps.
- **Debug overlay**: F1 toggles it. Movable, resizable window: frame and render counters, permanent and frame stack treemaps with selectable scopes, the last app frame's widget hierarchy, every live texture with a preview. Own UI, draw list and embedded ProggyForever font.
- **Memory**: no `malloc`; `VirtualAlloc` pages carved by the allocators in `src/Memory.h`. Block allocators reserve separate ranges for blocks and headers and commit both on demand. The draft fixed-stride list in `src/BlockList.h` uses these blocks for data and pointers (unit tests only). Rules: STYLE.md, Memory and strings.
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
- Remote listing tests run on the rclone stub in `src/tests/RemoteFileSourceTests.c`: an in-process `RcloneRPC` answering `operations/list`, `operations/copyfile`, `core/stats`, `job/status` and `job/stop` in rclone's reply shapes, with error and slow-job injection. `src/tests/TransferTests.c` runs the transfer queue on it.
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
- Under a script, `rclone-app.exe` uses `remotes-test.ini`, `app-test.ini`, `pending-test.jsonl`, `done-test.jsonl` and `failed-test.jsonl` beside the exe. Normal settings and history stay untouched.
- Under a script, file dialogs don't show: the app takes the paths of the script's last `dialog` command (`src/UiScript.h`).

### UI test scripts

Run each from the repository root (shot paths such as `build/debug-overlay-stats.png` are relative to the working directory): `build/rclone-app-<mode>/<exe> [--ui-overlay] --ui-script src/tests/ui/<script> --ui-dump build/ui-dump.txt`.

| Script | Exe | Checks |
| --- | --- | --- |
| `App.txt` | `rclone-app.exe` | no remotes: only the remote picker, no file list |
| `FileList.txt` | `rclone-app.exe` on the fake server (below) | adds its remote; browsing, `..` while loading, sorting, the 10,000 cap, switching remote, a failed listing; ends with no remotes |
| `Transfers.txt` | `rclone-app.exe` on the fake server | upload with a missing `.dir`, check Done, leave the remote for the next launch |
| `TransfersRestart.txt` | same exe and server, immediately after `Transfers.txt` | persisted upload, download and overwrite prompts, cancel one of 12, remote lock, Failed and Clear. Ends empty |
| `TransferErrors.txt` | fresh app and `TransferFixture.txt` server on 8392 | create directories `done-test.jsonl` and `dir-marker` beside the exe first. History, pending file and queue errors stay visible |
| `Pending.txt` | `rclone-app.exe` after TransfersRestart on the same server | exit with four uploads running and two queued |
| `PendingRestart.txt` | same exe and server, immediately after Pending | automatic restart, all six Done, remove remote |
| `RemoteSetup.txt` | `rclone-app.exe` | from an empty remote list: add, edit, select, delete; both INI files via `expect-file`; ends empty |
| `Playground.txt` | `playground.exe` | every playground widget |
| `Text.txt` | `playground.exe` | text alignment, line height, letter spacing, box width, markup |
| `TextField.txt` | `playground.exe` | text fields: typing, editing keys, selection, clipboard, password, multiline |
| `DebugOverlay.txt` | `playground.exe --ui-overlay` | the debug overlay |
| `DeviceLoss.txt` | `playground.exe` | GPU drop rebuilds the device; then `cmp build/device-before.png build/device-after.png` must succeed |
| `GlyphAtlas.txt` | `playground.exe`, `--ui-timeout 600` | **slow** (2 to 6 minutes): run it only when a change touches the glyph cache or atlas (`Text.c`) or texture creation and upload (`TextureStore.c`, `D3D11Renderer.c`). Fills the glyph atlas to 8192x8192, then drops the GPU; then `cmp build/glyph-atlas-full.png build/glyph-atlas-rebuilt.png` must succeed |

`FileList.txt` needs the delayed [fake S3 server](#fake-s3-server) over `UiFixture.txt`, which the build writes beside the exe (`fake-bucket/` with `sub/`, `many` (300 files), `huge` (10,050)): copy the build folder, run `s3-fake-server.exe UiFixture.txt 8091 300` in the copy and wait for its "Serving" line (seeding 10,359 objects takes about a minute). `Transfers.txt` needs `s3-fake-server.exe TransferFixture.txt 8092 300` in another fresh copy, with no `downloads` folder. Use a clean app folder too. Run `TransfersRestart.txt` in a second launch against the same server.

## App

### Remotes

- The Remote dropdown selects a saved remote. Add remote and Edit remote open a centered modal panel that dims the app and blocks background input; the debug overlay is suspended meanwhile. Delete remote is inside Edit remote.
- Endpoint is required. A blank Name becomes e.g. Remote 1. Secret starts masked; Show reveals it. Test connection is disabled.
- Two UTF-8 INI files beside the exe. `remotes.ini`: a section per remote, named after it: `endpoint`, `region`, `access_key_id`, `secret` (plain text), `bucket`. `app.ini`: `[app]` `selected` = the selected name; missing at startup, the first remote is selected. Up to 16 remotes.

### Browsing

- The file list shows the selected remote, listed through rclone: Name, Date modified, Type, Size; folders first, with folder and file icons.
- Root: the remote's bucket, or the bucket list when Bucket is empty. Switching, saving or deleting a remote reopens the root.
- Click a folder to open it; `..` goes up (also while a listing loads). Click a column header to sort by it, again to flip. Refresh lists the open folder again.
- Status line: `Loading...`, `N entries` or `Listing failed`; a failed listing shows rclone's error in the list, with Retry and Edit remote.
- Dates are S3's LastModified, in UTC. Every folder holds a zero-byte `.dir` object so it stays when empty; listings hide it. The [file index](src/FileIndex.h) keeps up to 10,000 entries.
- rclone gets the remote's settings as a JSON object in each rc call (provider Other), so it needs no remote in a config file. It still starts with `rclone.conf` next to the exe (never the user's own rclone config) and logs to `rclone.log`.

### Transfers

- Click selects a file, Ctrl+click adds or removes one, Shift+click selects a range; the status line shows the count and size.
- Download...: one selected file through the Save dialog, several into the folder the folder dialog picks.
- Upload...: the files picked in the Open dialog go into the open folder, plus a `.dir` when the folder has none (from the zero-byte `dir-marker` written beside the exe). The folder is listed again when the uploads end. Disabled while listing, on a failed listing, at the bucket list and in a listing cut at the 10,000 cap.
- An existing target (a local file, or a name in the open folder's listing) asks Overwrite / Skip / Cancel all first, with "Apply to remaining" when more exist; nothing starts until every one is answered.
- The [transfer queue](src/Transfer.h) runs each file as its own rclone `operations/copyfile` job (`_async`), at most 4 at a time, polling `job/status` and the job's `core/stats` bytes every 0.2 s.
- Pending shows up to four running jobs and the first 2,048 waiting files. Fixed 4 KB slots use 8 MiB and store texts in UTF-8. Both paths together must fit in 3,524 bytes, or the file isn't queued; a longer entry already in `pending.jsonl` is skipped and logged. The window refills from disk in queue order. Counts and bytes cover the entire queue. Cancel moves one transfer to Failed. Cancel all includes waiting files beyond the window.
- `pending.jsonl` beside the exe holds the queue and allows one writer. Each add appends a flushed PEND line. Completion writes history first, then overwrites and flushes the four state bytes (DONE, FAIL or CANC). A crash between writes can repeat a transfer.
- Launch scans forward in 64 KiB chunks with one 256 KiB line buffer, drops a torn tail, skips malformed lines and empties the file if nothing remains pending. Missing remotes and missing or changed upload sources (size or last write time) go to Failed. The saved remote is selected and remaining files restart automatically from byte zero.
- Finished transfers append to `done.jsonl` or `failed.jsonl` beside the exe. They survive restarts and remote changes. Clear truncates both files. The picker, Add remote and Edit remote stay disabled while transfers run or wait.
- Done and Failed show the newest 2048 and 1024 entries respectively, newest first. Their rings use the same 4 KB slots, 12 MiB in total. The error gets the space the paths leave, at least 512 bytes. Longer errors, and longer paths from older files, are cut in the slots. The files retain the full text up to the JSON line limit. An oversized append stays in memory and triggers a write error.
- One TransferManager owns the queue, both history rings and a [TransferDb](src/TransferDb.h) for all three files. A second instance logs the open failure and exits. The [JSONL layer](src/JsonlFile.h) owns file positions, append rollback, scanning and repair. Each queued transfer, active slot and history slot carries one file-local 64-bit record ID. IDs need no lookup table and expire on clear. All files share the forward reader. Only history searches backwards first to locate its newest rows. After loading, the queue trims any unterminated last line. Malformed lines are skipped.
- A scanned line over 256 KiB (including its newline), an unterminated suffix over 256 KiB or a startup window over 256 MiB means corrupt history. Startup clears only the affected file and shows a warning. The total file size is unrestricted. I/O or allocation failures preserve the file and show an error separately from queue errors.
- The JSONL writer and rclone requests share the string escaper. Both history and rclone replies use the streaming reader in `Json.c`.
- The bottom bar shows running and queued counts, bytes across all three tabs and Transfers... to open the window.
- Not yet: folder transfers, drag and drop.

### Fake S3 server

`s3-fake-server.exe <fixture> <port> [delayMs]` serves a [fixture](src/tests/S3Fixture.txt) from memory, anonymously, until killed. Add a remote with endpoint `http://127.0.0.1:<port>` and empty keys.

- `delayMs`: a relay in front of rclone's `serve s3` holds each request that long, so listings stay loading for a while.
- It locks its exe and `librclone.dll`, so a build next to it fails: run it from a copy of the build folder.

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
