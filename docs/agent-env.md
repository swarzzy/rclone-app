# Agent environment

How agents work with the owner, the Windows VM, Codex and the backlog. Private details (machine names, paths, bucket) are in the project's memory, not here.

## Working with the owner

- Standing order: work through the Todo issues one after another; continue after usage-limit resets. The owner reviews PRs later.
- "Create a task" means write or edit the issue only: no investigation or checks unless asked.

## Backlog

GitHub issues, shown on a GitHub Projects board (Todo / In progress / Done). Agents can't use Projects v2 (GraphQL is blocked); the owner moves cards, and `Closes #N` in a PR moves them on merge. Labels: platform, core, render, ui, rclone, testing.

## Windows VM

A throwaway Windows VM for builds, tests and the debugger; anything is allowed there, installs included. It has .NET 10, VS 2022 Build Tools, llvm-mingw, git with GitHub access, and the Codex CLI signed in. Reach it through Remote Control.

- Its shell doesn't search the current directory: run `.\build.bat`, not `build.bat`.
- Every build prints a harmless "'vswhere.exe' is not recognized" from vcvars64.bat.
- cdb can hang on the test exe; kill it.
- Codex: network with `-c sandbox_workspace_write.network_access=true`. Its sandbox can't write `.git` even with `--add-dir`, so the Remote Control session commits and pushes. Remote Control blocks force-push: after a rebase, push to a new `claude/*` branch.

## Test bucket

A disposable IDrive e2 S3 bucket; writes and wipes are allowed. Keys are in env vars `IDRIVE_ENDPOINT`, `IDRIVE_REGION`, `IDRIVE_BUCKET`, `IDRIVE_KEY`, `IDRIVE_SECRET` (never print the last two), set in cloud containers and as user env vars on the VM. rclone over env: `RCLONE_CONFIG_E2_TYPE=s3`, `_PROVIDER=IDrive`, `_ACCESS_KEY_ID`, `_SECRET_ACCESS_KEY`, `_ENDPOINT`, `_REGION`, with `--config /dev/null`.
