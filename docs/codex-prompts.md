# Codex prompts

Fill `<...>` and pass as `<prompt>` to the `codex exec` command in CLAUDE.md. Reports are short so Claude reads little.

## Build and test

```
Branch <branch>. Read AGENTS.md.
Run: build.bat clang, build.bat release clang, build.bat tests, build.bat (fresh debug exes), then every script in src/tests/ui/ from the repo root
with <exe> --ui-script <script> --ui-dump <dump>: rclone-app.exe for App.txt and FileList.txt, playground.exe for the
rest. Change no files.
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
inspecting variables along the common flows.
Change no files.
Report: one honest docs/DebuggerLog.md line (its format), plus file:line and variable values for any bug or surprise.
```
