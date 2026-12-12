# Agent lessons

- 2026-12-12: wrote full app spec upfront. Go step by step instead.
- 2026-12-12: kept rclone paths and errors as UTF-8 Str8 and converted per frame (PR 54). Text the app works on or shows is Str32 from the moment it is parsed; UTF-8 only at storage/OS/rclone-call boundaries.
