# Agent start here

rclone-based GUI for syncing local files with an S3 remote. Windows first, C17.

Roles: Claude is the main developer. Codex is the helper, mostly for validation. Claude plans and writes the code itself, but always remembers token-heavy work can go to Codex, and Codex can be consulted. Claude saves tokens: it hands testing and validation (marked **Codex** below) to Codex with a prompt from [docs/codex-prompts.md](docs/codex-prompts.md). Codex: do the task you were given and report results; don't delegate.

Running Codex (VM): in its own worktree of the branch (`git worktree add --detach ../<name> <branch>`), run `codex exec -m gpt-6.3-astra -c model_reasoning_effort=low -s workspace-write --ephemeral --add-dir <main-checkout>/.git -o out.txt "<prompt>"`. Without `--add-dir`, git fails inside its sandbox. Exit 0 = done, `out.txt` holds its report. Non-zero exit (limit or any error): Claude does that step itself, no retry.

Waiting for Codex: run it in the foreground with stdin closed (`< /dev/null`, or it can hang on input) and a 10-minute tool timeout. Never end the turn while it runs: the completion wake may never come. A longer run: start it in the background, then keep the turn alive with a foreground wait (Monitor, or a check every ~60 s) until `out.txt` exists or the process exits.

Codex thread: when the owner asks to chat with Codex in a thread, Claude is only a relay. Follow "Codex threads" in [docs/agent-env.md](docs/agent-env.md).

## 1. Read

1. [docs/agent-lessons.md](docs/agent-lessons.md): past mistakes. Don't repeat them.
2. [README.md](README.md): architecture, build, tests, UI test channel.
3. [STYLE.md](STYLE.md): code style. Follow it.
4. [docs/agent-env.md](docs/agent-env.md): working with the owner, the VM, Codex quirks, backlog, test bucket. [docs/product.md](docs/product.md): product vision and decisions.
5. Before UI work: the comment at the top of `src/Ui.h`. Before debugging: the tips in [docs/DebuggerLog.md](docs/DebuggerLog.md).

## 2. How to work

- No paper specs or big upfront plans. Grow the app in small steps, like clay: the simplest thing that works reliably, edge cases handled as they actually reproduce, then the next step.
- Compression-oriented: concrete code for today's problem; an abstraction only once real repetition shows its shape. No upfront flexibility (interface layers, OOP hierarchies, patterns, DI).
- Simplicity, control, deep understanding. Ignore dogma (Clean Code, SOLID); write like a 30-year C programmer who dislikes OOP.
- A solution that needs lots of edge-case logic is the wrong one; find another. Do fewer things, reliably.
- Only code the user asked for and that is used. No helpers, options or API "for later".
- rclone asks: don't trust them blindly. First check the ask is possible and sensible, and look for a better approach.
- Every token matters: keep answers, docs and log lines short. Never in names: identifiers are full and clear (STYLE.md, Naming).

## 3. Every feature (PR with code), in order

1. **Check first.** Pick how it will be checked (unit test, `--ui-script`, dump, debugger). Write the check; see it fail. No way to check yet: add the hook first.
2. **Implement** until the check passes.
3. **Build** debug and release (`build.bat`, `build.bat release`), no warnings. **Codex:** the clang builds (`build.bat clang`, `build.bat release clang`).
4. **Codex: run all tests:** `build.bat tests` and every script in `src/tests/ui/`.
5. **Docs.** UI change: the comment at the top of `src/Ui.h`. Build, tests, test channel or architecture change: README.md.
6. **Codex: review** the diff (correctness bugs, STYLE.md). Claude fixes the real issues, then redo 3-4.
7. **Codex: debugger.** Step through the new code once on the debug build with cdb, inspecting variables along the common flows. Claude appends its one honest line to [docs/DebuggerLog.md](docs/DebuggerLog.md).
8. **PR.** `Closes #N` for its issue. Say briefly what the review found and fixed, and the debugger outcome.

In the PR's review cycle: no new review; step through again only after a major change.

## 4. When the user says you got something wrong

Append one line to [docs/agent-lessons.md](docs/agent-lessons.md): date, what was wrong, what to do instead.
