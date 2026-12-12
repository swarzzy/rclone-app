# Decisions log

One line per decision: date, decision, who, status (active / superseded / dismissed).

- 2026-12-10: librclone loaded as a DLL via LoadLibrary; static c-archive rejected (MSVC can't use it). Dmitrii. Active.
- 2026-12-10: no core/app split. Dmitrii. Active.
- 2026-12-10: game-style loop, throttled when idle. Dmitrii. Active.
- 2026-12-10: malloc allowed if batched. Dmitrii. Superseded by the next line.
- 2026-12-10: no malloc; OS pages plus arenas. Dmitrii. Active.
- 2026-12-10: zero-init with `= {}`. Dmitrii. Superseded by the next line.
- 2026-12-10: zero-init with `= {0}` in C. Dmitrii. Active.
- 2026-12-10: UI test channel is a widget dump plus commands. Claude proposed, Dmitrii approved. Active.
- 2026-12-12: UTF-32 edit buffers; UTF-8 only for files and the OS. Dmitrii. Active.
- 2026-12-12: librclone trimmed to S3+local, DLL committed via Git LFS, separate C# build script. Dmitrii. Active.
- 2026-12-12: rclone bisync rejected for the sync model. Dmitrii. Active.
- 2026-12-12: E2E encryption via rclone crypt (requirement). Dmitrii. Active.
- 2026-12-12: upfront app spec (PR 41). Claude. Dismissed by Dmitrii in favour of step-by-step.
- 2026-12-12: debugger step-through only for OS/GPU/librclone/toolchain code and test hooks; skipped for logic covered by tests. One-line log entries. Claude. Proposed, pending Dmitrii (PR review).
