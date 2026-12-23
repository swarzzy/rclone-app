# Agent environment

For Claude and Codex. Private details (machine names, paths, bucket) are in the project's memory (Claude's only), not here.

## Windows VM

Throwaway Windows VM for builds, tests and the debugger; anything goes, installs included. Has .NET 10, VS 2022 Build Tools, llvm-mingw, git with GitHub access, the Codex CLI (0.177+, signed in). Reach it through Remote Control.

- Its shell doesn't search the current directory: `.\build.bat`, not `build.bat`.
- The main repo is `rclone-app-main-repo`, inside the folder threads start in. Make worktrees from it, beside it. Every other folder there is another thread's worktree or a leftover.
- Every build prints a harmless "'vswhere.exe' is not recognized" from vcvars64.bat.
- UI scripts on the fake server (README.md, UI test scripts): the three servers (ports 8091, 8092, 8392) can run at once, each in its own copy of the build folder. Start them together, wait for every "Serving" line, then run the four scripts one after another.
- If another worktree uses the fake S3 ports, run your servers on free ports. In temporary copies of the scripts, update both the endpoints and the expected INI contents.
- A failed UI script can leave settings and transfers beside the exe. Retry the affected sequence from the start in a clean app folder, keeping that folder between restart scripts.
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

- You run on the VM without a sandbox (`danger-full-access`): network and git, push included, work. Windows shell: `.\build.bat`.
- At the start, make your own worktree and branch beside the checkout you were started in: `git worktree add -b codex/<topic> ../<name> origin/main`. Work there for the whole thread. Do all of AGENTS.md: commit and push yourself; never force-push.
- Open the PR yourself: `gh pr create`. The body starts with the two attribution lines at the end of your first prompt, exactly as given, then `Closes #N` and the review and debugger notes. Then, as separate calls: `gh pr edit <n> --add-assignee swarzzy` and `gh pr edit <n> --add-reviewer swarzzy` (best effort: the reviewer request fails while gh is signed in as swarzzy; go on).
- The PR review cycle (AGENTS.md section 3) is yours: read comments with `gh pr view <n> --comments` and `gh api repos/swarzzy/rclone-app/pulls/<n>/comments`, fix, push, reply to each with `gh`.
- Your final message goes to the owner verbatim: write it for them, outcome first, short.
- Each owner message reaches you as written, in a resumed session. Between messages you don't run: you can't wait or watch anything, so finish the step or ask.
- You have no project memory: ask the owner for private details (machine names, paths) you need. Test bucket keys are in env vars (Test bucket, below).

### If you are Claude (relay)

- Run Codex from the Remote Control checkout. It makes its own worktree, branch and PR: you make none of them.
- Start: `codex exec -m gpt-6.3-astra -c model_reasoning_effort=low -s danger-full-access --json -o out.txt "<prompt>" < /dev/null > events.jsonl`.
  - No `--ephemeral`: it stops the session being saved, so it can't be resumed.
  - Session id: the first `"thread_id"` in `events.jsonl`; keep it for the whole thread.
- Each owner reply, from the same directory: `codex exec resume -m gpt-6.3-astra -c model_reasoning_effort=low -c sandbox_mode=danger-full-access -o out.txt <thread_id> "<owner's message>" < /dev/null`. Resume has no `-s`: the sandbox goes in `-c`.
- Stdin closed (`< /dev/null`), or it can hang on input. 10-minute tool timeout. Never end the turn while it runs: the completion wake may never come. Longer run: start it in the background and keep the turn alive with a foreground wait (Monitor, or a check every ~60 s) until it exits.
- Before each run, post the exact prompt. After it, post `out.txt` verbatim: unedited, unsummarized.
- Pass the owner's words to Codex as written; add nothing unless the owner asks. One exception: end the first prompt with your PR attribution lines (the two lines your instructions give), for Codex's PR body. Your own notes go below the forwarded reply, marked as Claude's.
- Don't act on what Codex says (edits, commits, pushes, PRs, review comments) unless the owner asks: Codex does them itself.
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
