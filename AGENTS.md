# Agent start here

rclone-based GUI for syncing local files with an S3 remote. Windows first, C17.

Rules for every agent. One agent per thread, Claude or Codex, picked by the owner; it does the whole task itself: worktree and branch, code, builds, tests, review, debugger, PR and its review comments. "Owner" is the person who runs the project.

**You are Codex:** first read [docs/agent-env.md](docs/agent-env.md), "If you are Codex". It says how your thread differs.

## 1. Read

1. [docs/agent-lessons.md](docs/agent-lessons.md): past mistakes. Don't repeat them.
2. [README.md](README.md): architecture, build, tests, UI test channel.
3. [STYLE.md](STYLE.md): code style. Follow it.
4. [docs/agent-env.md](docs/agent-env.md): Windows VM, cdb tips, Codex threads, test bucket, tasks and backlog (coordinator only).
5. [docs/product.md](docs/product.md): product vision and decisions.
6. Before UI work: the comment at the top of `src/Ui.h`. Before debugging: the cdb tips in docs/agent-env.md.

## 2. How to work

- No paper specs or big upfront plans. Grow the app in small steps, like clay: the simplest thing that works reliably, edge cases handled as they actually reproduce, then the next step.
- Compression-oriented: concrete code for today's problem; an abstraction only once real repetition shows its shape. No upfront flexibility (interface layers, OOP hierarchies, patterns, DI).
- Simplicity, control, deep understanding. Ignore dogma (Clean Code, SOLID); write like a 30-year C programmer who dislikes OOP.
- A solution that needs lots of edge-case logic is the wrong one; find another. Do fewer things, reliably.
- Only code the owner asked for and that is used. No helpers, options or API "for later".
- Design unclear: ask the owner before building.
- rclone-related asks: don't trust them blindly. First check the ask is possible and sensible; look for a better approach.
- Memory: before implementing, work out how the feature uses memory. If the `src/Memory.h` allocators don't fit, or using only them complicates the code: flag it to the owner with ideas and wait for a decision.
- Every token matters: short answers, docs and log lines. Not names: identifiers are full and clear (STYLE.md, Naming).

## 3. Every feature (PR with code), in order

1. **Check first.** Unit tests wherever possible; where impossible or hard, another check (`--ui-script`, dump, debugger). Write the check; see it fail. No way to check yet: add the hook first.
2. **Implement** until the check passes. Then break the feature once on purpose; see the check fail.
3. **Build** debug and release (`build.bat`, `build.bat release`), no warnings.
4. **Test:** `build.bat tests` and every UI script except those README.md marks as slow (UI test scripts).
5. **Docs.** UI change: the comment at the top of `src/Ui.h`. Build, tests, test channel or architecture change: README.md.
6. **Review** the diff, each with its own agent. Fix the real issues of both, then redo 3-4.
   1. General review: `/code-review`. Your host doesn't have it: a separate agent that looks for correctness bugs.
   2. Our rules and architecture: `/rules-review`.
7. **Debugger, only where tests can't see the state:** platform and input, GPU, timing and threads, build config; also when a test passes suspiciously or a bug can't be explained. Step the new code once with cdb on the debug build, walking the paths no test covers.
8. **PR.** `Closes #N`. Say briefly what the review found and fixed, and the debugger outcome if it ran.

PR review cycle:
- Before saying the PR is ready: read every review comment and address each one.
- No new step-6 review; redo step 7 only after a major change.
- Once, after the review cycle and before merge: `/style-cop` on the PR, then the clang builds (`build.bat clang`, `build.bat release clang`), no warnings.

Owner says `/interactive-pr`: follow [.claude/skills/interactive-pr/SKILL.md](.claude/skills/interactive-pr/SKILL.md) until they end it.

Owner says `/learn` or "save knowledge": follow [.claude/skills/learn/SKILL.md](.claude/skills/learn/SKILL.md).

Owner says `/wrong` or rejects your approach, or you are repeating a failed one: follow [.claude/skills/wrong/SKILL.md](.claude/skills/wrong/SKILL.md). Not for routine corrections.

Owner says `/dialectic`, or asks to stress test a claim or argue both sides: follow [.claude/skills/dialectic/SKILL.md](.claude/skills/dialectic/SKILL.md). Its two subagents only gather evidence.

Owner says `/rules-review`, or asks to check a PR against our rules: follow [.claude/skills/rules-review/SKILL.md](.claude/skills/rules-review/SKILL.md).

Owner says `/style-cop`, or asks for a style pass: follow [.claude/skills/style-cop/SKILL.md](.claude/skills/style-cop/SKILL.md).

## 4. When the owner says you got something wrong

Any correction counts: in chat, a PR review comment, or a changed decision.

- Same turn, before fixing it: append one line to [docs/agent-lessons.md](docs/agent-lessons.md): date, what was wrong, what to do instead.
- Commit it with the fix, in the same PR.
- Before every PR or "ready": was I corrected during this task? Then the line is there.
