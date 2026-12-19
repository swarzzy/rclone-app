# Agent lessons

- 2026-12-19: deleted this file when asked to move its lessons into the rules. Keep it; once its lessons are in the rules, only clear the lines.
- 2026-12-19: #81's rcParseTime was checked only through listings ("near now"), and the PR didn't explain the listing's memory use. Give each parser its own unit test with known values; put the memory plan in the PR.
- 2026-12-19: #98 combined allocator checks and cleared whole address blocks unnecessarily. Explain each invariant, initialize only used slots and check generated code for hot paths.
- 2026-12-19: In a Codex thread Claude made the worktree, branch and PR. Codex does all of them itself; Claude only relays.
- 2026-12-19: Transfer and Rclone took a stack mark in one function and rewound it in another. Keep each mark and its rewind in one function, nested; callees don't rewind a caller's mark.
