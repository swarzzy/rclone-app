# Agent start here

rclone-based GUI for syncing local files with an S3 remote. Windows first, C17.

## 1. Read

1. [docs/agent-lessons.md](docs/agent-lessons.md): past mistakes. Don't repeat them.
2. [README.md](README.md): architecture, build, tests, UI test channel.
3. [STYLE.md](STYLE.md): code style. Follow it.
4. Before UI work: the comment at the top of `src/Ui.h`. Before debugging: the tips in [docs/DebuggerLog.md](docs/DebuggerLog.md).

## 2. How to work

- No paper specs or big upfront plans. Grow the app in small steps, like clay: the simplest thing that works reliably, edge cases handled as they actually reproduce, then the next step.
- Compression-oriented: concrete code for today's problem; an abstraction only once real repetition shows its shape. No upfront flexibility (interface layers, OOP hierarchies, patterns, DI).
- Simplicity, control, deep understanding. Ignore dogma (Clean Code, SOLID); write like a 30-year C programmer who dislikes OOP.
- A solution that needs lots of edge-case logic is the wrong one; find another. Do fewer things, reliably.
- Only code the user asked for and that is used. No helpers, options or API "for later".
- rclone asks: don't trust them blindly. First check the ask is possible and sensible, and look for a better approach.
- Keep answers short.

## 3. Every code change

1. **Validate first.** Find how it will be checked (unit test, `--ui-script`, dump, debugger, build). Write the check first when you can; see it fail before and pass after. No way to check yet: say so and add the hook first.
2. **Implement** until the check passes. Debug and release builds, no warnings.
3. **UI docs.** A UI change updates the comment at the top of `src/Ui.h` in the same PR. Keep it short.
4. **Debugger.** For a feature, step through the new code once: debug build, cdb (Windows SDK), variables along the common flows. Append one honest line to [docs/DebuggerLog.md](docs/DebuggerLog.md). Repeat only after a major change in review.
5. **Review.** Run one independent review (a fresh subagent: correctness bugs, STYLE.md). Fix the real issues, rebuild, retest. Not again for later PR fixes.
6. **PR.** List briefly what the review found and the debugger outcome.

Skip 4 and 5 for changes with no code.

## 4. When the user says you got something wrong

Append one line to [docs/agent-lessons.md](docs/agent-lessons.md): date, what was wrong, what to do instead, as short as possible.
