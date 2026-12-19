# Agent environment

How agents work with the Windows VM, Codex and the backlog. Private details (machine names, paths, bucket) are in the project's memory, not here.

## Tasks and backlog (coordinator only)

Worker threads skip this section unless their task is about issues or the backlog.

- Standing order: work through the Todo issues one after another; continue after usage-limit resets. The owner reviews PRs later.
- "Create a task" means write or edit the issue only: no investigation or checks unless asked.
- Backlog: GitHub issues, shown on a GitHub Projects board (Todo / In progress / Done). Agents can't use Projects v2 (GraphQL is blocked); the owner moves cards, and `Closes #N` in a PR moves them on merge. Labels: platform, core, render, ui, rclone, testing.

## Windows VM

A throwaway Windows VM for builds, tests and the debugger; anything is allowed there, installs included. It has .NET 10, VS 2022 Build Tools, llvm-mingw, git with GitHub access, and the Codex CLI signed in. Reach it through Remote Control.

- Its shell doesn't search the current directory: run `.\build.bat`, not `build.bat`.
- Every build prints a harmless "'vswhere.exe' is not recognized" from vcvars64.bat.
- cdb can hang on the test exe; kill it.
- cdb: big `--ui-timeout` (a stopped app still burns wall-clock time); `dx` a by-value struct arg through `->` (x64 passes it by reference); locals are unavailable on a function's first instruction, break a line later; drive the app from a DPI-aware script, or posted coordinates get scaled.
- Codex: network with `-c sandbox_workspace_write.network_access=true`. Its sandbox can't write `.git` even with `--add-dir`, so the Remote Control session commits and pushes. Remote Control blocks force-push: after a rebase, push to a new `claude/*` branch.

## Codex threads

The owner can chat with Codex through a thread; the thread's Claude only relays.

- Run Codex in its own worktree of the branch (`git worktree add --detach ../<name> <branch>`), from that directory, with stdin closed (`< /dev/null`, or it can hang on input) and a 10-minute tool timeout. Never end the turn while it runs: the completion wake may never come. A longer run: start it in the background and keep the turn alive with a foreground wait (Monitor, or a check every ~60 s) until it exits.
- Start: `codex exec -m gpt-6.3-astra -c model_reasoning_effort=low -s workspace-write --add-dir <main-checkout>/.git --json -o out.txt "<prompt>" < /dev/null > events.jsonl`. Without `--add-dir`, git fails inside its sandbox. No `--ephemeral`: it stops the session being saved, so it can't be resumed. The session id is the first `"thread_id"` in `events.jsonl`; keep it for the whole thread.
- Each owner reply: `codex exec resume -m gpt-6.3-astra -c model_reasoning_effort=low -c sandbox_mode=workspace-write -o out.txt <thread_id> "<owner's message>" < /dev/null`. Resume has no `-s` or `--add-dir`: pass the sandbox with `-c`; if git fails in a resumed turn, Claude runs the git step.
- Before each run, post the exact prompt sent to Codex. After it, post `out.txt` verbatim, unedited and unsummarized. Pass the owner's words to Codex as written; Claude adds nothing unless the owner asks, and any note of its own goes below the forwarded reply, marked as Claude's.
- Claude doesn't act on what Codex says (edits, commits, pushes) unless the owner asks. Codex's own edits stay in its worktree; Claude commits and pushes them when the owner says so.
- Non-zero exit: post the error and stop; no retry.
- The Codex plugin for Claude Code isn't needed for this: the CLI gives exact prompts and verbatim replies.

## Test bucket

A disposable IDrive e2 S3 bucket; writes and wipes are allowed. Keys are in env vars `IDRIVE_ENDPOINT`, `IDRIVE_REGION`, `IDRIVE_BUCKET`, `IDRIVE_KEY`, `IDRIVE_SECRET` (never print the last two), set in cloud containers and as user env vars on the VM. rclone over env: `RCLONE_CONFIG_E2_TYPE=s3`, `_PROVIDER=IDrive`, `_ACCESS_KEY_ID`, `_SECRET_ACCESS_KEY`, `_ENDPOINT`, `_REGION`, with `--config /dev/null`.
