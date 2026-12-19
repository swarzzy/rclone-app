# Product

Long-term vision, not a plan: build step by step; decide details when a step needs them.

- Git-like for binary files, file level only. Panels: Remote (browse S3) and Working tree (one local folder).
- Pull only the files needed; the rest stays remote. No mounting. Commit selected or all (upload); manual Fetch, then pull remote changes.
- Conflict: warn and confirm, then overwrite and keep the other copy as `.conflict`.
- End-to-end encryption (contents and names, no chunking) via rclone crypt: required, but not in the first steps.

## Decisions

Active ones not visible in the code, README or STYLE.md. Date, decision.

- 2026-12-10: librclone is a DLL loaded with LoadLibrary; a static c-archive can't link with MSVC.
- 2026-12-10: one program, no core/app DLL split; the app calls the platform layer directly.
- 2026-12-12: rclone bisync rejected for the sync model. Instead our own per-file base state (remote size and LastModified, local size and mtime). Explored in the dismissed spec PR 41 (branch kept): deletes, accepted commit race, secrets in Credential Manager. Revisit when a step needs it.
- 2026-12-12: first remote listing is plain S3, no crypt yet.
- 2026-12-15 (#78): remotes live in our own INI (`remotes.ini`, `app.ini`; README, Remotes), not rclone.conf; plain-text secrets for now. The S3 form has no provider (always Other); Name is a free label. rclone is reached through connection strings built from our INI.
- 2026-12-18 (#81, not built yet): download through a Save dialog, upload through an Open dialog; existing target: ask. Transfers window, up to 4 at a time.
- 2026-12-19 (#81): the "connection string" is an rc fs JSON object (`{"type": "s3", ...}`): no quoting, no config file entry. Dates are S3 LastModified (`UseServerModTime`), free with the listing.
