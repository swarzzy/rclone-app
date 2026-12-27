# Product

Long-term vision, not a plan: build step by step; decide details when a step needs them.

- Git-like for binary files, file level only. Panels: Remote (browse S3) and Working tree (one local folder).
- Pull only the files needed; the rest stays remote. No mounting. Commit selected or all (upload); manual Fetch, then pull remote changes.
- Conflict: warn and confirm, then overwrite and keep the other copy as `.conflict`.
- End-to-end encryption (contents and names, no chunking) via rclone crypt: required, comes in stage 1.

## Stage 1 (current)

MVP: a file browser for encrypted S3 storage. Encryption comes before the folder work, so everything after it is built and checked on encrypted remotes. Steps, in order:

1. **Transfers** (PR 122, #129)
   - Done: real upload and download on the new queue; the remote stored in each record; slots freed when transfers finish.
   - Done (#132): progress per transfer: bytes, speed, total. Cancel, Cancel all, Clear; canceled transfers are just removed.
   - Done (#135): error texts, Retry and Retry all for failed ones. Transfers cut off by closing the app restart from zero.
2. **Encryption and remotes**
   - rclone crypt added to `librclone.dll`; listing and transfers go through it.
   - Password in the remote form. Bucket required: at the S3 root, crypt encrypts bucket names too.
   - Wrong-password check of our own: rclone skips names it can't decrypt, so the folder just looks empty.
   - Changing the password means uploading everything again.
   - S3 keys and the password protected with Windows DPAPI.
   - Test connection button.
3. **File operations** (#86)
   - Create folder, with its `.dir` file.
   - Delete files and folders, with a confirmation.
   - Rename files and folders. S3 has no rename: server-side copy plus delete, for every file in a renamed folder.
   - List basics: multi-select, sorting by name, size and date, refresh, keyboard shortcuts.
4. **Folders**
   - Done (#133): upload and download a folder with its subfolders, one transfer per file; uploads put a `.dir` in each.
   - Done: uploading a folder again sends only new and changed files, and asks about the changed ones.
   - Changed files are found by size and modified time. That should work on rclone's crypt remotes too (from its source, not tested).
   - Drop files and folders from Explorer to upload.
5. **Versioning**
   - List a file's versions; restore one by copying it over the current one, so nothing is lost.
   - Must be turned on for the bucket; keeps versions only from then on.
   - Old versions take paid storage: a cleanup is needed at some point.
   - Versions belong to one file name: a renamed file starts a new history.
   - rclone and its crypt support versions per docs and source; not tried on IDrive e2 yet.
6. **Final UI**: mockup agreed early, while transfers are being finished; built here.
   - Main window layout, toolbar, file list; remote form, dialogs, transfers window.
   - Empty, loading and error states.
7. **Release**
   - Real test pass: a very large file, a folder with thousands of files, long and non-Latin names, a lost connection. Encrypted names are longer, so deep paths reach S3's 1,024-byte key limit sooner.
   - App icon, version number, error log.

Not in stage 1: sync, dragging out to Explorer, whole-bucket search, file previews, share links (they would give only encrypted data), bandwidth limits.

## Decisions

Active ones not visible in the code, README or STYLE.md. Date, decision.

- 2026-12-10: librclone is a DLL loaded with LoadLibrary; a static c-archive can't link with MSVC.
- 2026-12-10: one program, no core/app DLL split; the app calls the platform layer directly.
- 2026-12-12: rclone bisync rejected for the sync model. Instead our own per-file base state (remote size and LastModified, local size and mtime). Explored in the dismissed spec PR 41 (branch kept): deletes, accepted commit race, secrets in Credential Manager. Revisit when a step needs it.
- 2026-12-12: first remote listing is plain S3, no crypt yet.
- 2026-12-15 (#78): remotes live in our own INI (`remotes.ini`, `app.ini`; README, Remotes), not rclone.conf; plain-text secrets at first, DPAPI since 2026-12-26. The S3 form has no provider (always Other); Name is a free label (up to 16 ASCII characters since 2026-12-26, transfers store it). rclone is reached through connection strings built from our INI.
- 2026-12-18 (#81, not built yet): download through a Save dialog, upload through an Open dialog; existing target: ask. Transfers window, up to 4 at a time.
- 2026-12-19 (#81): the "connection string" is an rc fs JSON object (`{"type": "s3", ...}`): no quoting, no config file entry. Dates are S3 LastModified (`UseServerModTime`), free with the listing.
- 2026-12-26: S3 keys in `remotes.ini` encrypted with DPAPI (current user), with an app ID generated from a seed as `pOptionalEntropy`. The ID only deters casual reading: the repo is public. The crypt password will use the same.
- 2026-12-26, for folders 2026-12-27: an upload checks S3 when the file is chosen and again right before it starts, by size and time, never by hash: crypt remotes make that hard (S3 has the MD5 of the encrypted bytes only). The local file must also still be the one that was chosen (size and modified time), else the upload fails. "Changed in S3" is another size or LastModified, "the same file" is the same size and stored modified time. A change during the upload is accepted. Programs that put the modified time back (VeraCrypt) make a changed file look the same: a folder upload leaves it out, uploading it as a single file sends it.
