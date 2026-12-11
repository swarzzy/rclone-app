# Project rules

rclone-based GUI app, Windows primarily, for syncing local files with an S3 remote. Language: C17.

Code style: [STYLE.md](STYLE.md). Follow it.

## Architecture

- Custom immediate-mode UI framework, inspired by Dear ImGui (https://github.com/ocornut/imgui).
- Rendering on DirectX 11, behind a separate rendering API layer so it can be replaced with OpenGL/Metal later.
- Handmade, bloat-free style: compiles into one executable, no external deps (everything needed is vendored in the repo), minimal repo, no third-party build system; we use a simple custom build script.

## rclone asks

Don't trust requests blindly. For any rclone-related ask, first check that it is possible and makes sense, and look for better approaches before implementing.

## Rules of thumb

- Keep answers short and meaningful.
- Do not overcomplicate the code.
- If a solution produces many edge cases that need complicated logic, it's a bad solution; look for something else.
- A good solution does fewer things, reliably, rather than trying to do more.
- Ignore modern dogma (Clean Code, SOLID, etc.); take useful bits only, never follow blindly. Write like a hardcore C programmer with 30 years of experience who dislikes OOP.
- No compiler warnings allowed: all builds treat warnings as errors (/WX). Fix the cause; don't silence warnings without a clear reason.

## Debugger step-through

When a session implements a feature, it steps through the new code with a debugger at least once on the debug build (cdb from Debugging Tools for Windows, installed with the Windows SDK), inspecting variables along the common-case flows. It then appends an entry to [docs/DebuggerLog.md](docs/DebuggerLog.md) in the same PR: date, feature/PR, what it stepped through, whether that was useful, and what it found, or "nothing found". The log is research on whether step-through pays off, so it is honest.

## Code review

When a session finishes code changes, before reporting done or marking a PR ready, it runs an independent review (a fresh subagent that did not write the code, checking correctness bugs and STYLE.md compliance), fixes the real issues found, rebuilds/retests, and briefly lists what the review found and fixed.
