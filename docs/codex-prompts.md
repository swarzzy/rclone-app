# Codex prompts

Fill `<...>` and pass as the `codex exec` prompt from a checkout of the branch. Reports are short so Claude reads little.

## Build and test

```
Branch <branch>, checked out at HEAD. Read AGENTS.md.
Run: build.bat clang, build.bat release clang, build.bat tests, then every script in src/tests/ui/ with
rclone-app.exe --ui-script <script> --ui-dump <dump>. Change no files.
Report one line per command: PASS or FAIL. For each FAIL add the first error lines (at most 10). Nothing else.
```

## Review

```
Branch <branch>. Review only the diff against main (git diff main...HEAD). You did not write it. Read AGENTS.md and STYLE.md.
Look for correctness bugs and STYLE.md violations. Skip praise, summaries and taste. Change no files.
Report one line per finding: file:line, severity (bug/style), what is wrong, the fix. None: "No findings".
```

## Debugger step-through

```
Branch <branch>. New code: <functions/files>. Flows: <how to drive it, e.g. src/tests/ui/X.txt>.
Read AGENTS.md and the tips in docs/DebuggerLog.md. Build debug (build.bat). Step through the new code once with cdb,
inspecting variables along the common flows. Fix nothing.
Append one honest line to docs/DebuggerLog.md (its format) and commit it on the branch.
Report: that line, plus file:line and the variable values for any bug or surprise.
```
