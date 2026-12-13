# Agent lessons

- 2026-12-12: wrote full app spec upfront. Go step by step instead.
- 2026-12-12: kept rclone paths and errors as UTF-8 Str8 and converted per frame (PR 54). Text the app works on or shows is Str32 from the moment it is parsed; UTF-8 only at storage/OS/rclone-call boundaries.
- 2026-12-13: block allocator built as one reserved region with uncommitted blocks and a separate sysGetPageSize, without asking how the owner wanted it. Instead: one committed page per block with a hidden header (allocator id, free-list next), page size from SysInput; on an unclear design, ask before building.
