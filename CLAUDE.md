# Agent start here

rclone-based GUI for syncing local files with an S3 remote. Windows first, C17.

Who works: each thread is run by one agent, Claude or Codex, picked by the owner. That agent does the whole task itself: code, builds, tests, review, debugger. A Codex thread is Codex's work relayed through the thread's Claude; see "Codex threads" in [docs/agent-env.md](docs/agent-env.md).

## 1. Read

1. [docs/agent-lessons.md](docs/agent-lessons.md): past mistakes. Don't repeat them.
2. [README.md](README.md): architecture, build, tests, UI test channel.
3. [STYLE.md](STYLE.md): code style. Follow it.
4. [docs/agent-env.md](docs/agent-env.md): the VM, Codex threads, test bucket, tasks and backlog (coordinator only). [docs/product.md](docs/product.md): product vision and decisions.
5. Before UI work: the comment at the top of `src/Ui.h`. Before debugging: the cdb tips in [docs/agent-env.md](docs/agent-env.md).

## 2. How to work

- No paper specs or big upfront plans. Grow the app in small steps, like clay: the simplest thing that works reliably, edge cases handled as they actually reproduce, then the next step.
- Compression-oriented: concrete code for today's problem; an abstraction only once real repetition shows its shape. No upfront flexibility (interface layers, OOP hierarchies, patterns, DI).
- Simplicity, control, deep understanding. Ignore dogma (Clean Code, SOLID); write like a 30-year C programmer who dislikes OOP.
- A solution that needs lots of edge-case logic is the wrong one; find another. Do fewer things, reliably.
- Only code the user asked for and that is used. No helpers, options or API "for later".
- Design unclear: ask the owner before building.
- rclone asks: don't trust them blindly. First check the ask is possible and sensible, and look for a better approach.
- Memory: before implementing, work out how the feature uses memory. If the allocators in `src/Memory.h` don't fit, or using only them makes the code complicated, flag it to the owner with ideas and wait for a decision.
- Every token matters: keep answers, docs and log lines short. Never in names: identifiers are full and clear (STYLE.md, Naming).

## 3. Every feature (PR with code), in order

1. **Check first.** Cover it with unit tests wherever possible; where that is impossible or hard, check it another way (`--ui-script`, dump, debugger). Write the check; see it fail. No way to check yet: add the hook first.
2. **Implement** until the check passes. Then break the feature once on purpose and see the check fail.
3. **Build** debug and release (`build.bat`, `build.bat release`), no warnings.
4. **Run all tests:** `build.bat tests` and every script in `src/tests/ui/`.
5. **Docs.** UI change: the comment at the top of `src/Ui.h`. Build, tests, test channel or architecture change: README.md.
6. **Review** the diff (correctness bugs, STYLE.md). Fix the real issues, then redo 3-4.
7. **Debugger, only where tests can't see the state:** platform and input, GPU, timing and threads, build config; also when a test passes suspiciously or a bug can't be explained. Step the new code once on the debug build with cdb, walking the paths no test covers.
8. **PR.** `Closes #N` for its issue. Say briefly what the review found and fixed, and the debugger outcome if it ran.

In the PR's review cycle: no new review; step through again only after a major change. Before saying a PR is ready, read every review comment and address each one. Once, after the review cycle and before merge: the clang builds (`build.bat clang`, `build.bat release clang`), no warnings.

## 4. When the user says you got something wrong

Any correction from the owner counts: in chat, a PR review comment, or a changed decision. In the same turn, before fixing it, append one line to [docs/agent-lessons.md](docs/agent-lessons.md): date, what was wrong, what to do instead. Commit it with the fix, in the same PR. Before every PR or "ready": was I corrected during this task? Then the line is there.
