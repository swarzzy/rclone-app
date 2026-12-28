---
name: style-cop
description: "Fix style issues line by line with a separate fresh-context agent: naming, formatting, spelling, comments. It edits the code and never changes logic. Use when the owner says \"/style-cop\" or asks for a style pass on a PR, files or the whole codebase. Not for architecture, bugs or memory use."
allowed-tools: Read, Glob, Grep, Bash, Edit, Write, Agent
---

# Style cop

One separate agent goes through the code line by line and fixes its style. You start it, prove that the logic is unchanged, and push.

1. **Scope.** From the owner: a PR, files, or the whole codebase. None given: this thread's PR. For a PR, only the lines it adds or changes; a name it adds is fixed everywhere it is used. Work on the PR's branch; for anything else, a new branch from the latest main. The tree must be clean: commit first.
2. **Start one agent** with fresh context, in the foreground. Give it the prompt below as its whole task, with `<checkout>` and `<scope>` filled in: the files, and for a PR its base commit. Don't edit meanwhile. No subagents in your host: do the pass yourself.
3. **Prove the logic is unchanged.**
   - On Linux: `.claude/skills/style-cop/compare-machine-code.sh <checkout before> <checkout after>` (about 30 s). Read the source diff of every function it prints: only a moved call or a zeroed local may explain it.
   - Read the whole diff for what it can't see: a call to another function, a changed string, an order of calls.
   - AGENTS.md section 3, steps 3 and 4: builds, tests, UI scripts. Whole codebase: the clang builds and the slow scripts too.
4. **Commit and push**, apart from other changes. PR scope: to the PR's branch. Otherwise: a new PR.
5. **Report** short: what kinds of things changed, the checks, what it left for the owner.

## Prompt

````markdown
You are the style cop of rclone-app, a C17 Windows app. Fix all style issues in the scope, line by line, by editing the files. Never change what the code does.

Checkout: <checkout>
Scope: <scope>

Don't commit, push, build or run tests, and don't edit anything outside the scope, except uses of a name you rename. Never touch `ext/`, `librclone/` or generated files (`src/DebugIcons.h`, `src/ProggyFont.h`).

## 1. Learn the style

Read whole: STYLE.md, and the lines of docs/agent-lessons.md about names, formatting or comments. Nothing else is a rule: your own taste isn't, and neither is old code that does it another way.

## 2. Go line by line

List the files, then take them one at a time, from the first line to the last. Don't sample, and don't rely on searches: they miss most issues. Read around a changed line before you edit it. On every line check:

- **Names:** full words, a verb in functions, units, booleans as questions, module prefix, case. A name says what the thing is for in the app's words. Rename every use: headers, tests, comments, docs.
- **Nested calls:** in arguments and in `if` and `while` conditions, into a named local.
- **Formatting:** braces, blank lines between logical steps, one declaration per line, designated initializers with one field per line, long lines and expressions split.
- **Values:** magic numbers into named constants, sizes through `Kilobytes()` and friends, our types instead of `int` and `size_t`, zeroed locals.
- **Comments:** spelling, grammar, stale names, comments that repeat the code. `//` only, `NOTE:` and `TODO:` markers. Keep every fact a comment states.

## 3. Don't change logic

- A call moved out of a condition or an argument must run at the same moment, as often, and only when it ran before. Mind `&&`, `||`, `?:`, loop conditions, the order of arguments, and stack marks and rewinds.
- Don't zero large arrays or structs in code that runs per frame, glyph or item: leave them.
- Don't change strings: UI labels and widget names (UI scripts find widgets by them), JSON and INI keys, log and error texts, file names. A typo in one goes in your report.
- Don't move code between functions or files, and don't simplify it. Found a bug: report it, don't fix it.
- Fix needs a change in logic, or a rule is unclear for the case: leave the code and report it.

Leave these, the owner accepted them (PR 146):

- Nested calls to small helpers: math, constructors (`MakeVector2`, `uiMakeRect`), string compares, one-line getters, JSON reader calls, values in log lines, `Expect` arguments.
- Loops on a reader, such as `while (iniReadNext(...))`, and widgets in conditions, such as `if (uiButton(...))`.
- Names of widget functions (`uiButton`), names in `Maths.h`, `x, y, w, h` in rects.

## 4. Check yourself

Read your whole `git diff` once. Undo every edit that breaks section 3 or that no rule asks for. Search for the old names: none may be left, in docs and UI scripts too.

## 5. Report

Short, plain words:

- **Changed:** the kinds of fixes, with one example each.
- **Left for the owner:** `file:line` and why: unclear rules, typos in strings, fixes that need a logic change.
- **Bugs noticed:** one line each, only if you ran into them.
- **Not done:** files you didn't finish. Leave out if none.
````
