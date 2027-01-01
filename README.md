# rclone-app

Windows-first GUI for syncing local folders with an S3 remote, built on rclone. C17, one executable. Code style and layer rules: [STYLE.md](STYLE.md).

## Architecture

- **UI**: custom immediate mode, like Dear ImGui. Documented at the top of `src/Ui.h`.
- **Rendering**: Direct3D 11 behind a small render API (draw lists in, pixels out), so OpenGL or Metal can replace it later. The renderer keeps every texture's pixels in `TextureStore.c`, shared by the backend and the tests: in blocks, or for a growable atlas (text, UI icons: `Atlas.c`) in one reserved range. So callers free theirs right after `rCreateTexture`, and a lost device is rebuilt from the copy.
- **rclone**: librclone (Go, built as a C shared library), loaded by the platform layer at startup; calls go through rclone's rc API. The rest of the app reaches S3 only through [RemoteFileSource](src/RemoteFileSource.h), which has nothing of rclone in it: another backend, such as the bare S3 API, replaces `RemoteFileSource.c`.
- **Main loop**: game-style update/render loop; when idle it renders only on change and otherwise sleeps.
- **Debug overlay**: F1 toggles it. Movable, resizable window: frame and render counters, treemaps of the permanent, frame and transfer stacks with selectable scopes, the last app frame's widget hierarchy, every live texture with a preview, a switch back to the old SDF edge shader. Own UI, draw list and embedded ProggyForever font.
- **Memory**: no `malloc`; `VirtualAlloc` pages carved by the allocators in `src/Memory.h`. Block allocators reserve separate ranges for blocks and headers and commit both on demand. The draft fixed-stride list in `src/BlockList.h` uses these blocks for data and pointers (unit tests only). Rules: STYLE.md, Memory and strings.
- **Dependencies**: none outside the repo; third-party source vendored in `ext/`.
- **Build**: no third-party build system; a small C# program (`src/build/`) drives `cl.exe` or llvm-mingw clang.

## Build

Needs the .NET 10 SDK and Visual Studio 2022 (or Build Tools) with the C++ workload. Outside a developer prompt, `build.bat` finds `cl.exe` through `vswhere`.

`build.bat [debug|release] [tests|icons] [msvc|clang]`, debug and msvc by default. `tests` builds the unit tests and runs them, `icons` makes [the icons](#icons) again, both instead of the app.

- Output: `build/rclone-app-<mode>/`: `rclone-app.exe` (the app), `playground.exe` (the UI framework's test screen: every widget, no rclone), `s3-fake-server.exe`; with `tests`, `rclone-app-tests.exe`.
- The build program calls the compiler once per target and always rebuilds everything. A new source file goes into its task in `src/build/Build.cs`.

### Icons

Each icon, and the circle that rounded boxes are drawn from, is an SVG in `src/icons/`. `build.bat icons` turns them into the distance fields the app draws: `assets/icons/*.png`, and `src/DebugIcons.h` for the debug overlay's two. Both are committed, so a normal build doesn't need it. It builds and runs two tools, which also work alone:

- `svg-to-png.exe <in.svg> <out.png> <height>` renders an SVG to a normal PNG with a transparent background ([nanosvg](https://github.com/memononen/nanosvg): no text, masks, clip paths or `<use>`).
- `png-to-sdf.exe <in.png> <out.png>` makes the distance field of the shape in a PNG's alpha channel; colors don't matter. The sides must be multiples of 16; the output is 16 times smaller plus 8 pixels of padding on each side, so 768x768 gives a 64x64 icon.

In an SVG, let shapes overlap where they join: edges that only touch can leave a gap.

### Clang (llvm-mingw)

Setup: unzip `llvm-mingw-<version>-ucrt-x86_64.zip` from the [llvm-mingw releases](https://github.com/mstorsjo/llvm-mingw/releases) anywhere; add its `bin` folder to PATH. VS is still needed for `fxc` (shaders). Output: `build/rclone-app-<mode>-clang/`, with a PDB, so cdb and VS debug it like the cl build. The exe needs only system DLLs (compiler-rt linked in, UCRT from Windows 10+).

### librclone

`librclone/librclone.dll`: rclone built as a C library with S3, local, memory and `serve s3`. Committed through Git LFS (clone with LFS installed); the build copies it next to the exe.

Rebuild, on Windows or Linux: `dotnet run --file librclone/BuildRclone.cs`. Needs `x86_64-w64-mingw32-clang` on PATH from any clang mingw-w64 toolchain (MSYS2 CLANG64, or llvm-mingw as above). The script downloads pinned Go into `build/temp/librclone` and cross-builds the Windows DLL. The rclone version is the one `librclone/go.mod` requires; Go checks every module download against sum.golang.org, so there is no go.sum. To update rclone: change the version in `go.mod`, run the script, then fix the version in `src/tests/RcloneTests.c`.

## Tests

### Unit tests

`build.bat tests` builds `rclone-app-tests.exe` next to the app and runs it; a failing test fails the script. One line per test and per failed check, in VS's jumpable `file(line)` form:

```
FAIL BaseArrayCount C:\code\rclone-app\src\tests/BaseTests.c(6): ArrayCount(values) == 8, got 7 != 8
2 passed, 1 failed
```

- `rclone-app-tests.exe <filter>` runs the tests whose name contains the filter.
- One `src/tests/<Module>Tests.c` per tested module. UI logic runs headlessly with renderer and platform stubs; the renderer stub keeps textures in the real texture store, emptied before each test.
- Remote listing tests run on the rclone stub in `src/tests/RemoteFileSourceTests.c`: an in-process `RcloneRPC` answering `operations/list`, `operations/stat`, `operations/mkdir`, `operations/copyfile`, `operations/deletefile`, `operations/delete`, `core/stats`, `job/status` and `job/stop` in rclone's reply shapes, with error and slow-job injection.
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
- Under a script, `rclone-app.exe` uses `remotes-test.ini`, `app-test.ini`, `pending-test.jsonl`, `done-test.jsonl` and `failed-test.jsonl` beside the exe. Normal settings and transfers stay untouched.
- Under a script, file dialogs don't show: the app takes the paths of the script's last `dialog` command (`src/UiScript.h`). `drop` stands in for files dropped on the window; real drops are off.

### UI test scripts

Run each from the repository root (shot paths such as `build/debug-overlay-stats.png` are relative to the working directory): `build/rclone-app-<mode>/<exe> [--ui-overlay] --ui-script src/tests/ui/<script> --ui-dump build/ui-dump.txt`.

| Script | Exe | Checks |
| --- | --- | --- |
| `App.txt` | `rclone-app.exe` | no remotes: only the remote picker, no file list |
| `FileList.txt` | `rclone-app.exe` on the fake server (below) | adds its remote; browsing, `..` while loading, sorting, the 10,000 cap, switching remote, a failed listing; ends with no remotes |
| `Transfers.txt` | `rclone-app.exe` on the fake server | an upload, the three tabs, the file downloaded back and compared, quit with 3 of 4 downloads left |
| `TransfersRestart.txt` | same exe and server, immediately after `Transfers.txt` | the 3 downloads left run, Done is kept, the overwrite prompt (Skip, Overwrite, Cancel all, Apply to remaining), a failed transfer with its error, Retry (Cancel, Skip, Overwrite), Retry all (also with an upload whose remote is gone), Cancel, Cancel all, Clear; ends with no remotes |
| `TransferCutOff.txt` | `rclone-app.exe` on a fresh `CutOffFixture.txt` server on 8394, no `big.bin` beside it | quits while a 300 MB download is running |
| `TransferCutOffRestart.txt` | same exe and server, immediately after `TransferCutOff.txt` | the download starts again and completes; then `big.bin` is there and no `big.bin.*.partial` |
| `TransferPause.txt` | `rclone-app.exe` on a fresh `CutOffFixture.txt` server on 8397, no `big.bin` beside it | Pause during a 300 MB download and a 300 MB upload, one more added while paused, Resume; all end in Done; ends with no remotes |
| `Folders.txt` | `rclone-app.exe` on a fresh `TransferFixture.txt` server on 8093, no folder `folders` beside it | a folder downloaded, uploaded elsewhere and downloaded over the first copy (Skip, Overwrite); a name Windows doesn't allow fails; uploaded again unchanged, changed and onto files of another program; canceled and failed reads queue nothing; quit with 2 changed files, a new one and two different `old.txt` waiting |
| `FoldersRestart.txt` | same exe and server, immediately after `Folders.txt` | the uploads left waiting run without a question; the second `old.txt` fails, as the first one changed the file in S3; ends with no remotes |
| `TransferErrors.txt` | fresh app and `TransferFixture.txt` server on 8392 | beside the exe first create directories `done-test.jsonl` and `dir-marker`, and a file `epoch.txt` with `touch -d '1970-01-01 00:00:00.5 UTC'`. File and queue errors show together; a failed lookup queues nothing |
| `TransferOldFiles.txt` | `rclone-app.exe` on a fresh `TransferFixture.txt` server on 8395 | beside the exe first create a folder `old-files` with `new.txt` and `before-1970.txt`, the second with `touch -d '1969-12-31 12:00:00 UTC'`. A file dated before 1970 is refused, alone or in a folder; the others are uploaded |
| `DropFiles.txt` | `rclone-app.exe` on a fresh `TransferFixture.txt` server on 8396, no folder `dropped` beside it, `--ui-timeout 240` | a file, a folder, an empty folder and a mix dropped on the window; only the file dropped by itself is asked about; canceled reading; a drop is ignored while a modal is open or the folder loads; ends with no remotes |
| `DeleteFiles.txt` | `rclone-app.exe` on a fresh `s3-fake-server.exe DeleteFixture.txt 8398 300`, no folder `deleted` beside it | Cancel in the confirmation, one file, several with a folder, everything in a folder (its `.dir` goes up first), Cancel while deleting, an upload that finishes during a delete; never a bucket |
| `DeleteErrors.txt` | `rclone-app.exe` on a fresh `s3-fake-server.exe DeleteFixture.txt 8399 300` | beside the exe first create a directory `dir-marker`. The `.dir` can't be written: nothing is deleted |
| `TransferRetryAll.txt` | `rclone-app.exe` on the `UiFixture.txt` server of `FileList.txt`, no folder `retry` beside it | Retry all takes more failed transfers than the 128 shown; ends with no remotes |
| `TransferRetryUnsaved.txt` | `rclone-app.exe` | beside the exe first copy `src/tests/ui/TransferRetryUnsaved.jsonl` as `failed-test.jsonl` and create a directory `pending-test.jsonl`. A retry that can't be saved stays in Failed |
| `RemoteSetup.txt` | `rclone-app.exe` | from an empty remote list: add, edit, select, delete; both INI files via `expect-file`; ends empty |
| `RemoteKeys.txt` | `rclone-app.exe` | from an empty remote list: saves a remote with keys, encrypted in the file; leaves it for the next launch |
| `RemoteKeysRestart.txt` | same exe, immediately after `RemoteKeys.txt` | reads the keys back; ends empty |
| `RemoteKeysLost.txt` | `rclone-app.exe` | copy `src/tests/ui/RemoteKeysLost.ini` beside the exe as `remotes-test.ini` first. Keys that don't decrypt load empty with a message; the file changes only on save; ends empty |
| `Playground.txt` | `playground.exe` | every playground widget |
| `Icons.txt` | `playground.exe` | a shot of every icon at 10 to 80 px and of boxes with several radii, to look at |
| `Text.txt` | `playground.exe` | text alignment, line height, letter spacing, box width, markup |
| `TextField.txt` | `playground.exe` | text fields: typing, editing keys, selection, clipboard, password, multiline |
| `DebugOverlay.txt` | `playground.exe --ui-overlay` | the debug overlay |
| `DebugOverlayTransfers.txt` | `rclone-app.exe --ui-overlay` | the debug overlay shows the transfer stack |
| `DeviceLoss.txt` | `playground.exe` | GPU drop rebuilds the device; then `cmp build/device-before.png build/device-after.png` must succeed |
| `GlyphAtlas.txt` | `playground.exe`, `--ui-timeout 600` | **slow** (2 to 6 minutes): run it only when a change touches the glyph cache or atlas (`Text.c`, `Atlas.c`) or texture creation and upload (`TextureStore.c`, `D3D11Renderer.c`). Fills the glyph atlas to 8192x8192, then drops the GPU; then `cmp build/glyph-atlas-full.png build/glyph-atlas-rebuilt.png` must succeed |

`FileList.txt` needs the delayed [fake S3 server](#fake-s3-server) over `UiFixture.txt`, which the build writes beside the exe (`fake-bucket/` with `sub/`, `many` (300 files), `huge` (10,050)): copy the build folder, run `s3-fake-server.exe UiFixture.txt 8091 300` in the copy and wait for its "Serving" line (seeding 10,359 objects takes about a minute). `Transfers.txt` needs `s3-fake-server.exe TransferFixture.txt 8092 300` in another fresh copy. Run `TransfersRestart.txt` in a second launch against the same server.

## App

### Remotes

- The Remote dropdown selects a saved remote. Add remote and Edit remote open a centered modal panel that dims the app and blocks background input; the debug overlay is suspended meanwhile. Delete remote is inside Edit remote.
- Endpoint is required. A blank Name becomes e.g. Remote 1. Secret starts masked; Show reveals it. Test connection is disabled.
- Two UTF-8 INI files beside the exe. `remotes.ini`: a section per remote, named after it (1 to 16 printable ASCII characters, no brackets; a section with another name isn't loaded and saving is off until it is fixed): `endpoint`, `region`, `access_key_id`, `secret`, `bucket`. `app.ini`: `[app]` `selected` = the selected name; missing at startup, the first remote is selected. Up to 16 remotes.
- `access_key_id` and `secret` are saved as base64, encrypted with Windows DPAPI for the current user on this PC. Keys that don't decrypt (another user or PC, plain text) load empty with a message; the next save drops them from the file.

### Browsing

- The file list shows the selected remote, listed through rclone: Name, Date modified, Type, Size; folders first, with folder and file icons.
- Root: the remote's bucket, or the bucket list when Bucket is empty. Switching, saving or deleting a remote reopens the root.
- Click a folder to open it (Ctrl+click and Shift+click select it); `..` goes up (also while a listing loads). Click a column header to sort by it, again to flip. Refresh lists the open folder again.
- Status line: `Loading...`, `N entries` or `Listing failed`; a failed listing shows rclone's error in the list, with Retry and Edit remote.
- S3 allows keys with an empty folder name, such as `a//x.txt`; the app doesn't. A listing or a folder transfer that meets one fails with an error that names it, and the remote form refuses a Bucket like `bucket/` or `bucket//a`.
- Dates are S3's LastModified, in UTC. S3 has no folders, so an empty one is kept by a zero-byte `.dir` object; listings hide it. The [file index](src/FileIndex.h) keeps up to 10,000 entries.
- rclone gets the remote's settings as a JSON object in each rc call (provider Other), so it needs no remote in a config file. It still starts with `rclone.conf` next to the exe (never the user's own rclone config) and logs to `rclone.log`.

### Deleting

- Delete removes the selected files and folders, with everything in them, after a confirmation. There is no undo. Disabled with nothing selected and at the bucket list: a bucket is never deleted.
- [FileDelete](src/FileDelete.h) runs one rclone job per selected entry, up to 32 at once: `operations/deletefile`, or `operations/delete` for a folder. A window shows "Deleting N of M". Cancel starts no more and stops the running ones; what is deleted stays deleted.
- A file that is already gone counts as deleted. After any other error the rest goes on; the window then shows how many failed and the first error.
- When every entry of a folder without a `.dir` is selected, the `.dir` is uploaded first, so the folder stays. If that fails, nothing is deleted. Not at the bucket's root or in a listing cut at the 10,000 cap.
- The selection in the file index is the work list, so the folder isn't listed again from the confirmation until the delete is done, also when an upload finishes meanwhile; then it is.
- A folder made by another program as a zero-byte object `name/` stays in the list: rclone doesn't delete that object.

### Transfers

- Click selects a file, Ctrl+click adds or removes a file or folder, Shift+click selects a range; the status line shows the count, and the size when no folder is selected.
- Download...: one selected file through the Save dialog, several or a folder into the folder the folder dialog picks.
- Upload...: the files picked in the Open dialog go into the open folder. Disabled while listing, on a failed listing, at the bucket list and in a listing cut at the 10,000 cap.
- An existing target (a local file, or a file in S3) asks Overwrite / Skip / Cancel all first, with "Apply to remaining" when more exist; nothing is written until every one is answered. For uploads each target is looked up in S3 first (`operations/stat`, up to 32 at a time) behind a "Checking files" window with Cancel; a failed lookup queues nothing and shows its error (a retry leaves only that transfer in Failed).
- An upload's record keeps the local file's size and modified time from when it was chosen, and what S3 had then: size and upload time (S3's LastModified), or nothing. Right before the upload both are looked at again. A local file that was changed or deleted fails with "The local file was changed"; Retry takes it as it is then. When the file in S3 is still the same or gone, the local one is sent. Else, when S3 has the local file already (same size and modified time, which rclone stores with every upload), it is done: the app was closed just after sending it. Else it fails with "The file in S3 was changed by someone else". So a restart asks nothing. A change made while the upload runs isn't noticed.
- Upload folder...: one folder from the folder dialog goes into the open folder under its own name. The app lists both sides; the local list has each file's size and time. Files S3 doesn't have are queued; the others are looked up like single uploads (up to 32 at a time; 10,000 took 40 seconds at 70 ms per request). The same size and modified time: left out without a question. Anything else, also an object without a stored modified time (another program uploaded it), asks Overwrite / Skip / Cancel all, with "Apply to remaining"; nothing is queued before the last answer. A file changed with its size and modified time kept (a VeraCrypt container) is left out too: send it with Upload..., which always asks.
- Files and folders dropped from Explorer on the window go into the open folder like Upload... and Upload folder... The folders are read one after another, then all files are checked and asked about together. The window takes a drop only while Upload... is enabled and no modal is open. Windows blocks drops from Explorer when the app runs as administrator.
- [FolderTransfer](src/FolderTransfer.h) reads a folder whole (rclone's `operations/list` with `recurse`) behind a "Reading folder" window with Cancel; every file then becomes one transfer. A failed or canceled read queues nothing of it. Uploads send a `.dir` (the zero-byte `dir-marker` written beside the exe) only to a folder with nothing in it, neither locally nor in S3: anything else in a folder keeps it, and every folder above. Downloads leave `.dir` out and make every folder with `operations/mkdir`, so empty ones arrive both ways.
- Downloading onto a folder that exists asks once for all its files. Each record keeps the answer: `overwrite` (rclone's `IgnoreTimes`: sent even when size and modified time are the same, as in a changed VeraCrypt container), `skip` (`IgnoreExisting`; the transfer ends in Done), or `fail` for folder downloads nobody was asked about (`Immutable`: a file already there fails when its size or modified time differs).
- Names are the same on disk and in S3: rclone's replacement of characters is off for local files (`encoding=Raw`). S3 allows names Windows doesn't: a download with `< > : " | ? * \`, a control character, an empty path part or one ending in a dot or space goes to Failed with "Windows doesn't allow this file name", the rest of the folder goes on. A folder with such a name isn't made: the log says so. A single file can be saved under another name. A local file dated before 1970 is refused when it is picked, the rest of the pick goes on. rclone skips symlinks and junctions.
- One transfer runs at a time, as an rclone background job (`operations/copyfile`) polled every 0.05 s. A failed one's error goes to the log and `failed.jsonl`, there cut to the space the paths leave in the record. After the last waiting upload the open folder is listed again.
- A transfer keeps its remote's name in a fixed 16-byte field, never its keys: they are looked up when it starts, so the selected remote can change meanwhile. If that remote is gone, the transfer fails.
- Chosen files are appended to `pending.jsonl` beside the exe through [TransferDb](src/TransferDb.h), one JSON object per line, written and read with `Json.c`. Both paths together must fit 4016 bytes of UTF-8.
- The [transfer manager](src/TransferManager.h) is a circular buffer of 128 slots. Pending records enter at its end in file order, and the first one runs. Once finished it leaves for `done.jsonl` or `failed.jsonl` and is marked finished in `pending.jsonl`, so a restart continues with the rest. Finished lines stay in `pending.jsonl`. A half-written last line is cut off at startup; a file that isn't ours is left alone and shows an error.
- Cancel removes a transfer: it shows in no tab and doesn't come back after a restart. A waiting one leaves its slot at once; the running one keeps it as "canceling" until rclone stopped, and is done if the copy completed first. Cancel all also empties `pending.jsonl`, so those without a slot are gone too.
- Pause, in the Pending tab, stops the running copy and starts nothing until Resume; the bottom bar says "Paused". The stopped transfer stays first and starts from zero again (rclone can't pause a copy or continue one), unless it completed first. New transfers can be added and wait. The pause isn't saved: after a restart the queue runs.
- The picks, the overwrite prompt, the bottom bar and the Transfers window live in [TransferUi](src/TransferUi.h), apart from `App.c`.
- The bottom bar shows how many slots are filled. Transfers... opens the window that lists them in its Pending tab, the running one with its bytes copied and speed. Done and Failed show the newest 128 transfers of their files, read from the last 256 KB when the tab opens or the file changes size. Clear empties the open tab's file. Failed shows each error under its transfer.
- Retry in Failed appends the transfer to `pending.jsonl` again and marks its line in `failed.jsonl` with `isFinished` 0, which reading skips. Uploads are looked up and asked about again first; Skip leaves them in Failed, and so does a failed lookup, while the rest goes on. Downloads keep their stored answer. Retry all does that for the whole file, also beyond the 128 shown. Once no failed transfer is left, the file is emptied.
- Closing the app cuts the running copy off, and it starts from zero at the next launch. A download's `.partial` file is replaced then. An upload over 200 MB leaves an unfinished multipart upload in the bucket, which takes up space and isn't listed: a lifecycle rule on the bucket can remove those.

### Fake S3 server

`s3-fake-server.exe <fixture> <port> [delayMs]` serves a [fixture](src/tests/S3Fixture.txt) from memory, anonymously, until killed. Add a remote with endpoint `http://127.0.0.1:<port>` and empty keys.

- `delayMs`: a relay in front of rclone's `serve s3` holds each piece of a request (up to 64 KB) that long, so listings stay loading for a while. A large upload takes many minutes: run `TransferPause.txt` on a server without it.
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
