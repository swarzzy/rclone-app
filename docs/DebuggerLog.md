# Debugger log

Research on whether step-through pays off, so honest. One line: date, feature, what was stepped, useful?, what it found.

cdb tips: big `--ui-timeout` (a stopped app still burns wall-clock time); `dx` a by-value struct arg through `->` (x64 passes it by reference); locals are unavailable on a function's first instruction, break a line later; drive the app from a DPI-aware script, or posted coordinates get scaled.

- 2026-12-11, MinGW clang build: wWinMain, appUpdate, call stack to the CRT. **Yes, bug:** MSVC frames in the "clang" exe; both toolchains wrote the same output folder. Fixed with a per-toolchain folder.
- 2026-12-11, Win32 platform layer (#4): DPI sizing, mouse capture, key press+release in one frame, WM_CHAR surrogates, file IO. A little; no bug. The review then found 3 bugs in the loop's sleep/wake paths, which had no breakpoints.
- 2026-12-11, Logger (PR 22): win32InitLog handle choice, sysLog sizes and UTF-16 count, detached run. A little; no bug. Showed a "DPI bug" was the DPI-unaware test script.
- 2026-12-11, Log file (PR 22): log path and WriteFile. **Yes, bug:** button messages used the last WM_MOUSEMOVE position instead of their own. Fixed.
- 2026-12-11, UI widgets and test channel (#20): button, slider, dropdown, scrollview, icons via Demo.txt. No; nothing found.
- 2026-12-11, Render while resizing (#27): WM_SIZE frame, swap chain waits. No; nothing found. The review found the catch-up updates.
- 2026-12-11, MemoryStack commit: commit branch of mmStackPushAligned. A little, confirmation; nothing found.
- 2026-12-11, Text rendering (#25): font metrics, glyph bake, line breaking. A little, confirmation; nothing found.
- 2026-12-11, Fonts prewarming (#31): prewarm loop, bake, atlas upload. A little, confirmation; nothing found.
- 2026-12-11, UI script checks, locators, shot (#24): check compare, scope, find, readback. A little; no bug. Found the wall-clock timeout gotcha.
- 2026-12-11, Text fields and clipboard (#32), twice (byte, then UTF-32): insert, hit-test, up/down, caret scroll. A little, confirmation; nothing found.
- 2026-12-12, UTF-32 in UI scripts (#37): decode, unescape, #id parse, shot path. A little, confirmation; nothing found. Found the `dx` by-reference gotcha.
- 2026-12-11, GPU drop test (#36): rLoseDevice, rBeginFrame, lost-frame redraw. **Yes, bug:** the test lost the device only after both shots, so it passed with re-upload broken. Fixed.
- 2026-12-12, Playground split (#48): APP_NAME log path, window class and title in both exes, the empty app's idle/resize/close, playground script exit. A little, confirmation; nothing found. D3D11 debug layer reports live objects at shutdown (old, shutdown path unchanged).
- 2026-12-12, librclone DLL and loader (#10): rcInit procs, config/setpath input, every rcCall return. A little, confirmation; nothing found. The real bug (`options/set` wants Go field `File`, not `log_file`) was caught by the test.
- 2026-12-12, S3 file list (#50): rcListStart/Poll, reply parse, uiBeginList, app polling, on RcloneInit and App.txt (no config; a local "s3" remote). A little, confirmation; nothing found. The dump's temp file showed up in a listing of the cwd.
- 2026-12-12, S3 fixture (#56): cdb confirmed the first PUT, three listed files, and the server ID passed to shutdown. No bug found.
- 2026-12-12, Fake S3 server: stepped s3SeedNext on the first fixture line. A little, confirmation: bucket `fixture-bucket` PUT 200, then `fixture-bucket/a&b.txt`, size 5, uploaded.
- 2026-12-12, File list items: uiBeginItem/uiEndItem and the click log, on FileList.txt. A little, confirmation; nothing found. active set on press, clicked on release, layout and id depth back to (2,2) after uiEndItem.
- 2026-12-13, S3 directories (#62): stepped the permanent-stack rewind in appUpdate and inspected target and current path lengths on entry and ascent with FakeS3.txt. Confirmed the root target was empty; no bug found.
- 2026-12-13, Debug overlay (#67): set g_Overlay.shown in cdb, stepped ovlRender over 40 frames: stats match the screen (105 widgets, permanent 5.9 MB), fps sample and gap reset. A little, confirmation; nothing found. Codex's own cdb run was blocked by the GUI approval.
- 2026-12-13, Debug overlay font (#67): stepped past txtPrewarm in cdb on OverlayFont. Confirmed the font loaded with 96 glyphs. No bug found.
- 2026-12-13, Memory treemaps (#67): stepped mmStackRewind in cdb on the MemoryScopes test. No bug found.
- 2026-12-13, Memory treemap scopes (#67): stepped the open-scope clamp in mmStackRewind on MemoryScopes. Confirmed one closed record survived compaction. No bug found.
- 2026-12-13, Memory treemap hover (#67): stepped the atlas outline and tooltip in the headless preview. Confirmed a two-pixel border and the tooltip offset at 96 DPI. No bug found.
- 2026-12-13, Block allocator: stepped lazy creation, system allocation, free, LIFO reuse, purge, and commit failure with MemoryBlock*, plus SysInput.pageSize (4096) in Win32 startup; then the `inUse` flag: `header->inUse` went `0 → 1 → 0 → 1` across new-page alloc, free and free-list reuse, and the double free hit the Assert at Memory.c:136 with `inUse = 0`. A little, confirmation of free-list updates, failed-commit cleanup and the flag. No bug found.
- 2026-12-13, File index (stage 1; functions since renamed: fiIsChildDir, appDrawFileList, appGetLastPathPart): fiAddDir, fiListDir, fiIsChild, appAddFakeDirs, appFileList, appBaseName, on the FileIndex tests and FileList.txt. A little, confirmation; nothing found. Chain break at i = 70 (8 bytes left, entry 56), new block used = 40; many/ 301 rows, rows [0, 26) built.
- 2026-12-14, File index (PR 75): stepped fiOpenDir, fiUpdate, fiAddEntry, fiSortEntries, remoteStartListDir and remotePollListDir on the FileIndex tests and FileList.txt. A little, confirmation of the listing deadline, first entry and six-entry bucket sort. No bug found.
- 2026-12-14, RemoteFileSource (#76): stepped config read, disk and fixture listings, directory dedup, failures, polling and restart rewind on the RemoteFileSource tests and FileList.txt. A little, confirmation: 8 KB stack ran out at fileCount 32 (used 7728), result cleared, restart rewound to 2096 and succeeded. No bug found. cdb hung once on the test exe until killed.
- 2026-12-15, Remote setup (#78): stepped add, selection, edit and delete in the scripted app. Confirmed the selected index, output count and null replacement on delete. The script passed. No bug found.
