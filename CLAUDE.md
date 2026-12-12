# Project rules

rclone-based GUI for syncing local files with an S3 remote. Windows first, C17. Architecture and build: [README.md](README.md). Code style: [STYLE.md](STYLE.md), follow it.

## How we work

- No paper specs or big upfront plans. Grow the app in small steps, like clay: the simplest thing that works reliably, edge cases handled as they actually reproduce, then the next step.
- Compression-oriented: concrete code for today's problem; an abstraction only once real repetition shows its shape. No upfront flexibility (interface layers, OOP hierarchies, patterns, DI).
- Simplicity, control, deep understanding. Ignore dogma (Clean Code, SOLID); write like a 30-year C programmer who dislikes OOP.
- A solution that needs lots of edge-case logic is the wrong one; find another. Do fewer things, reliably.
- Only code the user asked for and that is used. No helpers, options or API "for later".
- rclone asks: don't trust them blindly. First check the ask is possible and sensible, and look for a better approach.
- Keep answers short.

## Every code change

1. **Validate first.** Find how it will be checked (unit test, `--ui-script`, dump, debugger, build). Write the check first when you can; see it fail before and pass after. No way to check yet: say so and add the hook first.
2. **UI docs.** A UI change updates the comment at the top of `src/Ui.h` in the same PR. Keep it short.
3. **Debugger.** For a feature, step through the new code once before the PR: debug build, cdb (Windows SDK), variables along the common flows. Append one honest line to [docs/DebuggerLog.md](docs/DebuggerLog.md). Repeat only after a major change in review.
4. **Review.** Before the PR, run one independent review (a fresh subagent: correctness bugs, STYLE.md). Fix the real issues, rebuild, retest, list briefly what it found. Not again for later PR fixes.

Skip 3 and 4 for changes with no code.

## Logs

- [docs/agent-lessons.md](docs/agent-lessons.md): read at session start. When the user says something you did was wrong, append one line: date, what was wrong, what to do instead.
- [docs/decisions-log.md](docs/decisions-log.md): one line per important decision (user's or yours): date, decision, who, status. Never delete; update the status.

Every token matters: keep log lines as short as possible.
