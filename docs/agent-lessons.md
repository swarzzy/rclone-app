# Agent lessons

- 2026-12-12: wrote full app spec upfront. Go step by step instead.
- 2026-12-12: kept rclone paths and errors as UTF-8 Str8 and converted per frame (PR 54). Text the app works on or shows is Str32 from the moment it is parsed; UTF-8 only at storage/OS/rclone-call boundaries.
- 2026-12-13: shipped the debug overlay (PR 68) with only a manual screenshot as its check. Every feature gets an automated test written first (unit test or UI script); make the code reachable from the tests if it isn't.
- 2026-12-13: PR 68 read raw `keys[]`, used CRT snprintf, rewound to a zero mark and left magic numbers. Use the sysGetKey* helpers, stb_sprintf, marks from mmStackGetMark, named constants.

- 2026-12-15: sysReadFile chose a mark based on the file size. Always use one named "file buffer" mark for the allocation.
