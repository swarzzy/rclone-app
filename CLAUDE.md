# Project rules

rclone-based GUI app, Windows primarily, for syncing local files with an S3 remote. Language: C17.

Code style: [STYLE.md](STYLE.md). Follow it.

## Architecture

- Custom immediate-mode UI framework, inspired by Dear ImGui (https://github.com/ocornut/imgui).
- The UI framework is documented in the comment at the top of `src/Ui.h`: architecture, usage examples, and the tricky parts. Every change to the UI updates it in the same PR. Keep it short.
- Rendering on DirectX 11, behind a separate rendering API layer so it can be replaced with OpenGL/Metal later.
- Handmade, bloat-free style: compiles into one executable, no external deps (everything needed is vendored in the repo), minimal repo, no third-party build system; we use a simple custom build script.

## How we build the app

1. No big features planned on paper in advance. Explore by development in small steps; find each edge case in practice and handle it when it is actually reproducible.
2. Shape the app iteratively, like clay. Early versions may be far from the final thing. Make the simplest possible thing, make sure it works reliably with its edge cases solved, and only then move to something more complex.
3. Compression-oriented: write concrete code that solves today's problem; pull out an abstraction only once real repetition shows what it should be. Do not design for flexibility upfront (layers of interfaces, OOP hierarchies, design patterns, dependency injection).
4. Simplicity, control and deep understanding.

So: no big plans, no paper specs, no Figma designs with features we don't yet understand in practice.

## rclone asks

Don't trust requests blindly. For any rclone-related ask, first check that it is possible and makes sense, and look for better approaches before implementing.

## Rules of thumb

- Keep answers short and meaningful.
- Do not overcomplicate the code.
- If a solution produces many edge cases that need complicated logic, it's a bad solution; look for something else.
- A good solution does fewer things, reliably, rather than trying to do more.
- Ignore modern dogma (Clean Code, SOLID, etc.); take useful bits only, never follow blindly. Write like a hardcore C programmer with 30 years of experience who dislikes OOP.
- Write only the code the user asked for, and only code that is used. No helpers, options or API "for later".
- Keep code readable: no heavy one-liners. Details in STYLE.md.
- No compiler warnings allowed: all builds treat warnings as errors (/WX). Fix the cause; don't silence warnings without a clear reason.

## Validate first

Before implementing anything, find how it will be checked: a unit test, a UI test script (`--ui-script`), a dump, a debugger run, a build. Write the check first when you can (test-driven), and see it fail before the change and pass after. A test of a test hook (device loss, timing, shots) must fail on a build with the feature broken on purpose; a hook can pass without testing anything. If there is no way to check something yet, say so and add the missing tool or test hook first.

## Debugger step-through

When a session implements a feature that touches the OS, the GPU, librclone or the build toolchain, or adds a test hook, it steps through the new code with a debugger once before opening the PR, on the debug build (cdb from Debugging Tools for Windows, installed with the Windows SDK). Put breakpoints on what decides whether code runs (early-outs, sleeps, waits, message order) and on values crossing the OS boundary, not only on the code that runs. Skip it for pure logic already covered by unit tests or UI-script dumps: there it has never found anything.

It then appends one line to [docs/DebuggerLog.md](docs/DebuggerLog.md) in the same PR: date, feature, what was stepped, whether it was useful, what it found or "nothing found". Honest: the log is research on whether step-through pays off. A new cdb gotcha goes in the log's tips line.

Skip it for changes with no code (docs, rules). During the PR's review cycle, step through again only after a major code change.

## Agent lessons

Read [docs/agent-lessons.md](docs/agent-lessons.md) at session start. When the user reports something you did as incorrect, append one line: date, what was wrong, what to do instead. Every token matters: keep it as short as possible.

## Decisions log

Record every important decision, by the user or by you, in [docs/decisions-log.md](docs/decisions-log.md), one line: date, decision, who, status. Keep superseded and dismissed ones; update their status instead of deleting them.

## Code review

When a session finishes code changes, it runs an independent review once, before opening the PR (a fresh subagent that did not write the code, checking correctness bugs and STYLE.md compliance), fixes the real issues found, rebuilds/retests, and briefly lists what the review found and fixed. Skip it for changes with no code. Later fixes during the PR's review cycle don't need another review.
