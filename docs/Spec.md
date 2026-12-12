# App spec (v1)

Status: draft. A Windows app that works like git for binary files, at file level only: the user pulls the files they need from an S3 bucket into a local folder, works on them, and commits changes back. Other users do the same, and the app shows who changed what. It has no content diffs and no history (versioning is planned later).

## Terms

- **Remote**: one S3 bucket (optionally a prefix in it), set up in the app.
- **Working tree**: one local folder the app manages. It holds only what the user pulled.
- **Base**: for each tracked file, the remote version and the local size/mtime recorded at the last pull or commit. Every status is a compare against the base.
- **Tracked**: a file or folder the user pulled. A tracked folder also picks up new remote files under it.

v1 has one remote and one working tree.

## How it works

rclone (librclone) is only the transport: `operations/list`, `operations/stat`, `operations/copyfile`, `operations/deletefile`. The app keeps the base itself, in `<working tree>/.rclone-app/state`. The app never scans that folder.

We don't use `rclone bisync`. It syncs the whole tree both ways in one run, so it can't do selective commit, partial pull or a separate fetch.

**Encryption**: end to end, via rclone `crypt` over the S3 remote. S3 only ever sees encrypted content and names. Settings: `filename_encryption = standard`, `directory_name_encryption = true`, `filename_encoding = base64` (S3 keys are case-sensitive, and base64 keeps names short). Crypt keeps one object per file (no chunking) and reports the exact plain size. It has no hashes, and we don't need any.
- **Keys**: a password plus a salt (`password2`). Every user of the bucket needs both. If they are lost, the data can't be recovered. Changing them means re-uploading everything.
- **Storage**: rclone.conf only "obscures" passwords (reversible). The app keeps the S3 secret and the crypt passwords in Windows Credential Manager (DPAPI) and builds the remotes in memory at startup, writing no rclone.conf. Still to verify through librclone.
- **Still visible to S3**: sizes (roughly), mtimes, folder structure and file count. Names are deterministic, so the same name encrypts the same everywhere.
- **Bucket**: holds only files written through crypt. Anything else fails to decrypt and is skipped.
- **Names**: the S3 key limit is 1024 bytes and encrypted names are longer, roughly 1.4x per segment plus padding. Local paths longer than about 700 bytes fail with a per-file error.
- The DLL needs `backend/crypt` added (#10 is S3 + local only).

**Remote version** = size + server LastModified, as listed. LastModified changes on every upload, and reading it needs no extra request per object (rclone's own mtime metadata costs a HEAD per file). We list with `UseServerModTime`. Still to verify on the test bucket: that IDrive e2 behaves like this, that the flag works through the rc API, and that it passes through crypt.

**Local change** = size or mtime differs from the base. Rename counts as delete + add.

## Statuses

B = base, L = local file, R = remote object (as of the last fetch).

| Status | When | Commit does | Pull does |
|---|---|---|---|
| Unchanged | L = B, R = B | nothing | nothing |
| Modified | L != B, R = B | upload | - |
| Added | L exists, not tracked, R absent | upload, start tracking | - |
| Deleted | L missing, R = B | delete on remote | - |
| Remote modified | L = B, R != B | - | download |
| Remote deleted | L = B, R missing | - | delete local |
| Remote new | R exists under a tracked folder, L absent | - | download |
| Conflict | L != B and R != B (either side may be a delete), or Added with R present | warn, then upload | warn, then download |

**Conflict**: the app warns and asks for confirmation. Then it does what the user asked for (upload or download), and keeps the losing side's copy as `name.conflict.ext` in the working tree. On upload that copy is the remote version, downloaded first.

**Remove from working tree**: deletes the local copy and stops tracking it, and the remote is untouched. It's the way to free disk space. Deleting a file in Explorer always means "delete on remote at next commit".

**Folders**: S3 has no folders. Deleting a folder deletes every file under it, and empty folders don't sync.

## Flows

1. **First run**: the S3 setup form (endpoint/provider, region, access key, secret, bucket[/prefix]), the encryption password and salt (shown with a "lost password = lost data" warning, for an empty bucket or one already set up), and a **Test** button that lists and decrypts the bucket, then the working tree folder picker. Both can be changed later in Settings.
2. **Browse and pull**: the remote panel lists the bucket lazily, one folder at a time. The user selects files or folders and clicks **Pull**. They download into the same relative paths, and the base is recorded.
3. **Work**: the user edits files in the folder with any app. The working tree panel rescans on window focus and on **Refresh** (no file watcher in v1).
4. **Commit**: the user selects changed files (or all) and clicks **Commit**. The confirm dialog lists the uploads and deletions, and deletions are marked as permanent. Before each file, the app stats the remote. If the remote no longer matches the base, it's a conflict, so warn. After each upload, it records the new base.
5. **Fetch**: a manual button. It lists the remote under tracked paths and updates the remote statuses. Nothing downloads until the user pulls.
6. **Pull changes**: the user selects incoming changes (or all), then clicks **Pull**.
7. **Progress and errors**: transfers run as async rclone jobs, with progress and Cancel. Errors are per file, and one failed file doesn't stop the rest. Example: a file locked by another app.

## Screens

1. **Setup / Settings**: the S3 form, the encryption password and salt, Test, the working tree folder.
2. **Main window**:
   - toolbar: Fetch, Refresh, Pull, Commit
   - left: **Remote** panel, a tree of the bucket, with tracked items marked
   - right: **Working tree** panel, a tree with a status icon and checkbox per file, plus a "changed only" filter
   - bottom: status bar (last fetch time, active job progress, Cancel), expandable to a per-file error list
3. **Commit confirm**: the file list with an action per file (upload/delete), with conflicts highlighted.
4. **Conflict warning**: "changed on both sides", with the action to take and where the other copy is saved.

## Known limits (v1)

- **Commit race**: two users commit the same file within seconds. Both pass the pre-upload check, and the last upload wins. The first user's version is lost on the remote, and their next pull overwrites their local copy too. Later fix: a lock object on the remote, or conditional writes if the backend supports them.
- No history, no undo of a commit or a remote delete.
- Renames are delete + add, so a renamed big file is re-uploaded.

## Open questions

- **Ignore list**: editor temp files (`~$x.docx`, `*.tmp`) would show as Added. Should there be a built-in default list, or a user-editable one?
- **Big files**: is a progress bar per file needed, or is the total enough?
