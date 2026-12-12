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

## 3. Every feature (PR with code), in order

1. **Check first.** Pick how it will be checked (unit test, `--ui-script`, dump, debugger). Write the check; see it fail. No way to check yet: add the hook first.
2. **Implement** until the check passes.
3. **Build** all four, no warnings: `build.bat`, `build.bat release`, `build.bat clang`, `build.bat release clang`.
4. **Run all tests**: `build.bat tests` and every script in `src/tests/ui/`.
5. **Docs.** UI change: the comment at the top of `src/Ui.h`. Build, tests, test channel or architecture change: README.md.
6. **Review.** One fresh subagent reviews the diff (correctness bugs, STYLE.md). Fix the real issues, then redo 3-4.
7. **Debugger.** Step through the new code once on the debug build with cdb, inspecting variables along the common flows. Append one honest line to [docs/DebuggerLog.md](docs/DebuggerLog.md).
8. **PR.** `Closes #N` for its issue. Say briefly what the review found and fixed, and the debugger outcome.

In the PR's review cycle: no new review; step through again only after a major change.

## 4. Delegating to Codex

Optional, for a bounded subtask with a clear spec (a function plus its test, a mechanical edit across files). Not for design, debugging or rclone questions.

- Give it its own worktree: `git worktree add ../<name> -b <branch>`, run from there.
- Command: `codex exec -s workspace-write --ephemeral --add-dir <main-checkout>/.git -o <out.txt> "<task>"`. Without `--add-dir` git doesn't work inside its sandbox (a worktree's `.git` points outside it). The prompt names the files to touch, says follow STYLE.md, and says not to commit. Exit 0 = done; `-o` holds its summary.
- Our side owns the result: read `git diff`, then steps 3-8 above as usual. Codex's summary is not proof.
- On a usage-limit or any other error (non-zero exit): do the work ourselves, don't wait or retry.

## 5. When the user says you got something wrong

Append one line to [docs/agent-lessons.md](docs/agent-lessons.md): date, what was wrong, what to do instead, as short as possible.
