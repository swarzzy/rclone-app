# Agent environment

For Claude and Codex. Private details (machine names, paths, bucket) are in the project's memory (Claude's only), not here.

## Windows VM

Throwaway Windows VM for builds, tests and the debugger; anything goes, installs included. Has .NET 10, VS 2022 Build Tools, llvm-mingw, git with GitHub access, the Codex CLI (signed in). Reach it through Remote Control.

- Its shell doesn't search the current directory: `.\build.bat`, not `build.bat`.
- Every build prints a harmless "'vswhere.exe' is not recognized" from vcvars64.bat.
- Claude: Remote Control blocks force-push; after a rebase, push to a new `claude/*` branch.

### cdb tips

- cdb can hang on the test exe; kill it.
- Big `--ui-timeout`: a stopped app still burns wall-clock time.
- `dx` a by-value struct arg through `->` (x64 passes it by reference).
- Locals are unavailable on a function's first instruction; break a line later.
- Drive the app from a DPI-aware script, or posted coordinates get scaled.

## Codex threads

The owner chats with Codex through a thread. Codex runs on the VM; the thread's Claude only relays.

### If you are Codex

- You run sandboxed in a git worktree of the task's branch on the VM (Windows shell: `.\build.bat`). Network may be off; if a step needs it, say so.
- git reads work; writes don't (the sandbox can't write `.git`). So no commit, push, PR or GitHub comments. Leave your edits in the worktree; Claude commits and pushes them, and opens the PR, when the owner says so.
- AGENTS.md section 3: do steps 1-7. For step 8, end your reply with a ready PR title and body (`Closes #N`, review and debugger notes). Review comments: work from what the owner passes you.
- Section 4: still append the lesson line to docs/agent-lessons.md; it goes in with the commit.
- Your final message goes to the owner verbatim: write it for them, outcome first, short.
- Each owner message reaches you as written, in a resumed session. Between messages you don't run: you can't wait or watch anything, so finish the step or ask.
- You have no project memory: ask the owner for private details (machine names, paths) you need. Test bucket keys are in env vars (Test bucket, below).

### If you are Claude (relay)

- Run Codex from its own worktree of the branch (`git worktree add --detach ../<name> <branch>`).
- Start: `codex exec -m gpt-6.3-astra -c model_reasoning_effort=low -s workspace-write --add-dir <main-checkout>/.git --json -o out.txt "<prompt>" < /dev/null > events.jsonl`.
  - Without `--add-dir`, git fails in its sandbox. Even with it, the sandbox can't write `.git`, so Codex can't commit; you do (below).
  - Network: add `-c sandbox_workspace_write.network_access=true`.
  - No `--ephemeral`: it stops the session being saved, so it can't be resumed.
  - Session id: the first `"thread_id"` in `events.jsonl`; keep it for the whole thread.
- Each owner reply, from the same directory: `codex exec resume -m gpt-6.3-astra -c model_reasoning_effort=low -c sandbox_mode=workspace-write -o out.txt <thread_id> "<owner's message>" < /dev/null`. Resume has no `-s` or `--add-dir`: sandbox via `-c`; if git fails in a resumed turn, run the git step yourself.
- Stdin closed (`< /dev/null`), or it can hang on input. 10-minute tool timeout. Never end the turn while it runs: the completion wake may never come. Longer run: start it in the background and keep the turn alive with a foreground wait (Monitor, or a check every ~60 s) until it exits.
- Before each run, post the exact prompt. After it, post `out.txt` verbatim: unedited, unsummarized.
- Pass the owner's words to Codex as written; add nothing unless the owner asks. Your own notes go below the forwarded reply, marked as Claude's.
- Don't act on what Codex says (edits, commits, pushes) unless the owner asks. Codex's edits stay in its worktree; commit and push them, and open the PR from Codex's title and body, when the owner says so.
- Non-zero exit: post the error and stop; no retry.
- The Codex plugin for Claude Code isn't needed: the CLI gives exact prompts and verbatim replies.

## Test bucket

Disposable IDrive e2 S3 bucket; writes and wipes allowed.

- Env vars `IDRIVE_ENDPOINT`, `IDRIVE_REGION`, `IDRIVE_BUCKET`, `IDRIVE_KEY`, `IDRIVE_SECRET` (never print the last two): set in cloud containers and as user env vars on the VM.
- rclone over env: `RCLONE_CONFIG_E2_` + `TYPE=s3`, `PROVIDER=IDrive`, `ACCESS_KEY_ID`, `SECRET_ACCESS_KEY`, `ENDPOINT`, `REGION`, with `--config /dev/null`.

## Tasks and backlog (coordinator only)

Worker threads skip this unless their task is about issues or the backlog.

- Standing order: work through the Todo issues one after another; continue after usage-limit resets. The owner reviews PRs later.
- "Create a task": write or edit the issue only; no investigation or checks unless asked.
- Backlog: GitHub issues on a GitHub Projects board (Todo / In progress / Done). Agents can't use Projects v2 (GraphQL is blocked): the owner moves cards; `Closes #N` in a PR moves them on merge. Labels: platform, core, render, ui, rclone, testing.
