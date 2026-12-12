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

**Remote version** = size + server LastModified, as listed. LastModified changes on every upload, and reading it needs no extra request per object (rclone's own mtime metadata costs a HEAD per file). We list with `UseServerModTime`. Still to verify on the test bucket: that IDrive e2 behaves like this, and that the flag works through the rc API.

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

1. **First run**: the S3 setup form (endpoint/provider, region, access key, secret, bucket[/prefix]) and a **Test** button that lists the bucket, then the working tree folder picker. Both can be changed later in Settings.
2. **Browse and pull**: the remote panel lists the bucket lazily, one folder at a time. The user selects files or folders and clicks **Pull**. They download into the same relative paths, and the base is recorded.
3. **Work**: the user edits files in the folder with any app. The working tree panel rescans on window focus and on **Refresh** (no file watcher in v1).
4. **Commit**: the user selects changed files (or all) and clicks **Commit**. The confirm dialog lists the uploads and deletions, and deletions are marked as permanent. Before each file, the app stats the remote. If the remote no longer matches the base, it's a conflict, so warn. After each upload, it records the new base.
5. **Fetch**: a manual button. It lists the remote under tracked paths and updates the remote statuses. Nothing downloads until the user pulls.
6. **Pull changes**: the user selects incoming changes (or all), then clicks **Pull**.
7. **Progress and errors**: transfers run as async rclone jobs, with progress and Cancel. Errors are per file, and one failed file doesn't stop the rest. Example: a file locked by another app.

## Screens

1. **Setup / Settings**: the S3 form, Test, the working tree folder.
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
- **Secrets**: where the S3 secret is stored (rclone config obscuring vs Windows Credential Manager). This is part of #12.
- **Big files**: is a progress bar per file needed, or is the total enough?
