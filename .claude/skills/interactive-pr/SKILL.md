---
name: interactive-pr
description: Interactive PR mode. The owner adjusts the code change by change; each change is applied, built with MSVC debug and pushed, with no testing until the mode ends.
---

# Interactive PR mode

The owner tweaks the PR change by change and re-tests everything at the end. The mode lasts until the owner says it ends.

## Each change

1. Apply exactly what the owner asked.
2. Build: `.\build.bat` only (MSVC debug, app target), no warnings. Not `tests`: it runs them.
3. Commit and push to the thread's PR branch (no PR yet: open a draft).
4. Reply in one line: what changed, the commit.

Skip everything else: unit tests, UI scripts, release and clang builds, review, debugger, docs, new checks.

## When the owner ends the mode

Run the full AGENTS.md section 3 loop on the whole PR diff: checks (add missing ones), debug and release builds, `build.bat tests`, every UI script, docs, review, debugger where needed. Fix, push, report.
