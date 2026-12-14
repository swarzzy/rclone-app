# Agent lessons

- 2026-12-12: wrote full app spec upfront. Go step by step instead.
- 2026-12-12: kept rclone paths and errors as UTF-8 Str8 and converted per frame (PR 54). Text the app works on or shows is Str32 from the moment it is parsed; UTF-8 only at storage/OS/rclone-call boundaries.
- 2026-12-13: block allocator built as one reserved region with uncommitted blocks and a separate sysGetPageSize, without asking how the owner wanted it. Instead: one committed page per block with a hidden header (allocator id, free-list next), page size from the platform (now SysInfo, given to appInit); on an unclear design, ask before building.
- 2026-12-13: FileIndex names were short and vague (`next`, `used`, `dirSize` for characters, `fiBlockStart` with no verb); the owner had to reverse-engineer the code. Never shorten names to save tokens: full words, verb-first functions, Size/Length/Count/Offset units, links that say where they lead (STYLE.md, Naming).
- 2026-12-13: read the page size from SysInput on the first update, so FileIndex was created lazily. Machine constants known at start go in SysInfo, given to appInit.
- 2026-12-14: told the owner PR 75 was ready without reading his PR review comments. Before saying a PR is ready, read its review comments and address each one.
