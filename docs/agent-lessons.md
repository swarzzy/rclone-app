# Agent lessons

- 2026-12-19: deleted this file when asked to move its lessons into the rules. Keep it; once its lessons are in the rules, only clear the lines.
- 2026-12-19: #81's rcParseTime was checked only through listings ("near now"), and the PR didn't explain the listing's memory use. Give each parser its own unit test with known values; put the memory plan in the PR.
- 2026-12-19: #98 combined allocator checks and cleared whole address blocks unnecessarily. Explain each invariant, initialize only used slots and check generated code for hot paths.
- 2026-12-19: In a Codex thread Claude made the worktree, branch and PR. Codex does all of them itself; Claude only relays.
- 2026-12-19: Transfer and Rclone took a stack mark in one function and rewound it in another. Keep each mark and its rewind in one function, nested; callees don't rewind a caller's mark.
- 2026-12-19: #85 kept every transfer's texts on one stack that only grew. Before coding, map each piece of data to its lifetime per state and give each lifetime its own memory; ask the owner if it doesn't fit Memory.h.
- 2026-12-19: #101 added a private 256 KB error buffer for one call's result. Use the two shared scratch stacks (Scratch): results on second, calls' scratch on first.
- 2026-12-19: #101's row lookup walked every row before the visible one, in one function mixing three walks. Skip whole groups with counts you already keep; one walk per function.
- 2026-12-19: #101 dropped transfers silently when the block pool ran out. Handle a rare failure with one simple, visible action (stop all, show it), not partial recovery or silent loss.
- 2026-12-19: #101 hid sizeof behind a macro, used positional initializers, packed steps without blank lines. Check the diff against STYLE.md (initializers, blank lines, long expressions) before review, not after.
- 2026-12-19: #101 built widget ids from entry addresses (collide, reused memory). Give an object a stable id when created and carry it through moves.
- 2026-12-19: Asked not to test, Claude ran `build.bat tests`, which also runs them. Build only the app targets then.
- 2026-12-19: #104 missed JSON branches despite full line coverage. Measure branch coverage with the JSON tests alone and check both sides of each input limit.
- 2026-12-19: #104 assembled JSON punctuation and escapes in transfer history. Keep object writing in Json.c and pass fields from TransferDb.
- 2026-12-20: #104 hid truncation in a read helper and let history warnings mask queue failures. Separate scanning from repair and keep queue errors visible.
- 2026-12-22: Asked to drop stb for kerning, Claude designed our own font parser; the owner meant not calling stb while rendering. Ask which use of a dependency should go before designing its replacement.
- 2026-12-22: Proposed separate reserved stacks for the glyph cache. Subsystems don't create memory stacks: use the permanent and temporary stacks they are given, and size tables for them.
- 2026-12-22: #114: read "can't we just start pack over?" as emptying the glyph cache and changed the task; the owner wanted the cache kept. When a short question can mean two designs, say which one you read before changing the task.
