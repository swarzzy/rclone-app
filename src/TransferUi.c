#define MM_SCOPE_NAME "Transfer"

#include "TransferUi.h"
#include "AppUi.h"
#include "Strings.h"
#include "Utf8.h"

#include <string.h>

// NOTE: A file or folder of the batch the user just chose, held until the overwrite prompt has answered for every
// existing target.
typedef struct PendingTransfer
{
    TransferDirection direction;
    Str8 remoteName;
    Str8 remotePath;
    Str8 localPath;
    uptr size;
    b32 isFolder;
    RemoteExisting existing;
    b32 needsCheck; // NOTE: Look its target up in S3 first: that sets doesTargetExist and replacedVersion.
    b32 isFromFolder; // NOTE: Left out without a question when S3 has the same file.
    b32 doesTargetExist; // NOTE: Cleared once the prompt answers for it.
    RemoteVersion replacedVersion;
    i64 localModifiedTime100ns; // NOTE: Uploads: as in TransferRecord, of the same moment as size.
    b32 isSkipped; // NOTE: Never a folder: skipping one skips only the files that exist in it.
    u64 failedId; // NOTE: Retries: the failed TransferRecord's id.
    struct PendingTransfer* nextPendingTransfer; // NOTE: Set by xferuiAddPending. 0 for the batch's last one.
} PendingTransfer;

typedef enum TransferTab
{
    TransferTab_Pending,
    TransferTab_Done,
    TransferTab_Failed,
    TransferTab_Count
} TransferTab;

// NOTE: Windows, in 96-DPI units like every size below.
#define XFERUI_WINDOW_WIDTH 860.0f
#define XFERUI_WINDOW_HEIGHT 480.0f
#define XFERUI_PROMPT_WIDTH 520.0f
#define XFERUI_PROMPT_HEIGHT 160.0f // NOTE: Room for the title, two lines of text, the buttons and the padding.
#define XFERUI_WAIT_HEIGHT 130.0f // NOTE: The "Reading folder" and "Checking files" windows.
#define XFERUI_WINDOW_PADDING 12.0f
#define XFERUI_BUTTON_WIDTH 72.0f
#define XFERUI_WIDE_BUTTON_WIDTH 90.0f
#define XFERUI_RETRY_ALL_WIDTH 80.0f
#define XFERUI_CHECKBOX_WIDTH 180.0f
#define XFERUI_BAR_TEXT_WIDTH 180.0f
#define XFERUI_BAR_BUTTON_WIDTH 100.0f
#define XFERUI_PAUSED_WIDTH 60.0f
// NOTE: Cells of the Transfers window's rows.
#define XFERUI_DIRECTION_WIDTH 40.0f
#define XFERUI_NAME_WIDTH 150.0f
#define XFERUI_MAX_FINISHED_COUNT 128
#define XFERUI_PROGRESS_WIDTH 140.0f
#define XFERUI_STATE_WIDTH 70.0f
#define XFERUI_CANCEL_WIDTH 60.0f
#define XFERUI_RETRY_WIDTH 60.0f
#define XFERUI_FAILED_LINE_COUNT 2 // NOTE: List rows per failed transfer: its cells, then its error.
#define XFERUI_MAX_ERROR_SIZE Kilobytes(1)
#define XFERUI_MAX_CHECK_COUNT 32 // NOTE: Targets looked up at the same time.

struct TransferUi
{
    // NOTE: This struct and what lives as long as it, then from batchStart the picked files and their texts. Push nothing that
    // must stay after xferuiCreate: xferuiEndPending rewinds to batchStart.
    MemoryStack* stack;
    MemoryStackMark batchStart;
    // NOTE: Both rewound by the app after every update.
    MemoryStack* frame;
    MemoryStack* secondFrame;
    ScriptRunner* runner;
    b32 isScript;
    TextFont* font;

    TransferDb db;
    TransferManager manager;
    Str8 dirMarkerPath; // NOTE: A zero-byte file beside the exe, uploaded as an empty folder's ".dir".
    Str8 queueError; // NOTE: From the last pick. The next one clears it.
    u8 queueErrorText[XFERUI_MAX_ERROR_SIZE]; // NOTE: queueError's text when it isn't a literal.
    Str8 fileError; // NOTE: Stays until the app exits.
    b32 areTransfersShown;
    u32 tab; // NOTE: A TransferTab.
    UiScroll transferListScroll[TransferTab_Count];
    // NOTE: The Done or Failed tab's rows, newest first, as read at finishedChangeCount.
    TransferRecord finishedRecords[XFERUI_MAX_FINISHED_COUNT];
    u32 finishedCount;
    u32 finishedTab; // NOTE: A TransferTab, TransferTab_Pending before the first read.
    u32 finishedChangeCount; // NOTE: TransferDb's doneChangeCount or failedChangeCount.
    UiScroll transfersBodyScroll; // NOTE: Only pads the Transfers window; it never scrolls.
    UiScroll promptScroll; // NOTE: Only pads the overwrite prompt.
    PendingTransfer* firstPendingTransfer; // NOTE: 0 when nothing is picked. In the order they were picked or found.
    PendingTransfer* lastPendingTransfer;
    PendingTransfer* promptedTransfer; // NOTE: The one the overwrite prompt asks about, while it's shown.
    b32 isRetrying; // NOTE: The batch comes from the failed file.
    b32 isChecking; // NOTE: The targets of the batch are being looked up.
    RemoteFileLookupJob checks[XFERUI_MAX_CHECK_COUNT];
    PendingTransfer* checkedTransfers[XFERUI_MAX_CHECK_COUNT]; // NOTE: The one each running check is for.
    PendingTransfer* nextCheckedTransfer; // NOTE: Where to look for the next one to check. 0 after the last.
    f64 lastCheckSeconds;
    UiScroll checkingScroll; // NOTE: Only pads the "Checking files" window.
    b32 isReadingFolder;
    PendingTransfer* folderPendingTransfer; // NOTE: The folder being read. folder is its transfer.
    FolderTransfer folder;
    UiScroll readingScroll; // NOTE: Only pads the "Reading folder" window.
    Str8 pendingRemoteName;
    b32 isOverwritePromptShown;
    b32 shouldApplyToRemaining;
};

TransferUi* xferuiCreate(MemoryStack* stack, Scratch scratch, ScriptRunner* runner, b32 isScript, TextFont* font,
    Str8 exeDirectory)
{
    mmStackGetMarkNamed(stack, "transfers");
    TransferUi* transferUi = mmStackPush(stack, sizeof(TransferUi));

    Str8 pendingFileName = isScript ? Str8Lit("pending-test.jsonl") : Str8Lit("pending.jsonl");
    Str8 doneFileName = isScript ? Str8Lit("done-test.jsonl") : Str8Lit("done.jsonl");
    Str8 failedFileName = isScript ? Str8Lit("failed-test.jsonl") : Str8Lit("failed.jsonl");
    Str8 pendingPath = str8Concat(stack, exeDirectory, pendingFileName);
    Str8 donePath = str8Concat(stack, exeDirectory, doneFileName);
    Str8 failedPath = str8Concat(stack, exeDirectory, failedFileName);
    Str8 dirMarkerPath = str8Concat(stack, exeDirectory, Str8Lit("dir-marker"));
    if (!transferUi || !pendingPath.data || !donePath.data || !failedPath.data || !dirMarkerPath.data)
    {
        return 0;
    }

    memset(transferUi, 0, sizeof(*transferUi));
    transferUi->stack = stack;
    transferUi->batchStart = mmStackGetMark(stack);
    transferUi->frame = scratch.first;
    transferUi->secondFrame = scratch.second;
    transferUi->runner = runner;
    transferUi->isScript = isScript;
    transferUi->font = font;
    transferUi->dirMarkerPath = dirMarkerPath;

    b32 areFilesOpen = tdbOpen(&transferUi->db, transferUi->frame, pendingPath, donePath, failedPath);
    if (!areFilesOpen)
    {
        transferUi->fileError = Str8Lit("Couldn't open the transfer files.");
    }
    return transferUi;
}

// NOTE: The last part of a local path: "b.txt" of "C:\\a\\b.txt".
static Str8 xferuiGetLastLocalPathPart(Str8 path)
{
    Str8 name = path;
    uptr nameStartIndex = path.size;
    while (nameStartIndex && path.data[nameStartIndex - 1] != '\\' && path.data[nameStartIndex - 1] != '/')
    {
        nameStartIndex -= 1;
    }
    name.data += nameStartIndex;
    name.size -= nameStartIndex;
    return name;
}

// NOTE: Under a script the dialogs return the script's dialog answer instead of showing; none cancels.
static b32 xferuiShowOpenFilesDialog(TransferUi* transferUi, Str8** paths, u32* pathCount)
{
    if (transferUi->isScript)
    {
        return srunTakeDialogPaths(transferUi->runner, transferUi->frame, paths, pathCount);
    }
    return sysShowOpenFilesDialog(transferUi->frame, paths, pathCount);
}

static b32 xferuiShowSaveDialog(TransferUi* transferUi, Str8 fileName, Str8* path)
{
    if (transferUi->isScript)
    {
        Str8* paths = 0;
        u32 pathCount = 0;
        b32 isAnswered = srunTakeDialogPaths(transferUi->runner, transferUi->frame, &paths, &pathCount);
        *path = isAnswered ? paths[0] : *path;
        return isAnswered;
    }
    return sysShowSaveDialog(transferUi->frame, fileName, path);
}

static b32 xferuiShowFolderDialog(TransferUi* transferUi, Str8* path)
{
    if (transferUi->isScript)
    {
        Str8* paths = 0;
        u32 pathCount = 0;
        b32 isAnswered = srunTakeDialogPaths(transferUi->runner, transferUi->frame, &paths, &pathCount);
        *path = isAnswered ? paths[0] : *path;
        return isAnswered;
    }
    return sysShowFolderDialog(transferUi->frame, path);
}

static void xferuiEndPending(TransferUi* transferUi)
{
    transferUi->firstPendingTransfer = 0;
    transferUi->lastPendingTransfer = 0;
    transferUi->isOverwritePromptShown = 0;
    transferUi->isReadingFolder = 0;
    transferUi->isRetrying = 0;
    transferUi->isChecking = 0;

    mmStackRewind(transferUi->stack, transferUi->batchStart);
}

// NOTE: Starts an empty batch. xferuiEndPending ends it.
static b32 xferuiBeginPending(TransferUi* transferUi, Str8 remoteName)
{
    Assert(!transferUi->firstPendingTransfer); // NOTE: The prompt is modal: no new pick while a batch waits.
    Assert(transferUi->stack->used == transferUi->batchStart.used);
    mmStackGetMarkNamed(transferUi->stack, "picked files");
    transferUi->shouldApplyToRemaining = 0;

    Str8 noPath = {0};
    transferUi->queueError = noPath;

    transferUi->pendingRemoteName = str8Concat(transferUi->stack, remoteName, Str8Lit(""));
    if (transferUi->pendingRemoteName.size != remoteName.size)
    {
        xferuiEndPending(transferUi);
        transferUi->queueError = Str8Lit("Couldn't queue every file.");
        return 0;
    }
    return 1;
}

// NOTE: Copies the text, cut to XFERUI_MAX_ERROR_SIZE.
static void xferuiSetQueueError(TransferUi* transferUi, Str8 text)
{
    Str8 cutText = utf8Cut(text, XFERUI_MAX_ERROR_SIZE);
    memcpy(transferUi->queueErrorText, cutText.data, cutText.size);
    transferUi->queueError.data = transferUi->queueErrorText;
    transferUi->queueError.size = cutText.size;
}

// NOTE: Copies the transfer to the end of the batch, its paths right after it on the stack. An upload gets the local
// file's size and time of this moment, or from the folder's listing: only that version is sent. A file dated before 1970 is
// refused: the transfer files keep no negative times.
static void xferuiAddPending(TransferUi* transferUi, PendingTransfer pending)
{
    b32 isTooOld = pending.isFromFolder && pending.localModifiedTime100ns <= 0;
    b32 isCheckedUpload = pending.direction == TransferDirection_Upload && pending.existing != RemoteExisting_Skip;
    if (isCheckedUpload && !pending.isFolder && !pending.isFromFolder)
    {
        SysFileInfo local = sysGetFileInfo(transferUi->frame, pending.localPath);
        pending.size = local.size;
        pending.localModifiedTime100ns = local.modifiedTime100ns;
        isTooOld = local.doesExist && local.modifiedTime100ns <= 0;
    }
    if (isTooOld)
    {
        Str8 name = xferuiGetLastLocalPathPart(pending.localPath);
        Str8 text = str8Concat(transferUi->frame, name, Str8Lit(": files dated before 1970 can't be uploaded."));
        xferuiSetQueueError(transferUi, text);
        return;
    }

    PendingTransfer* addedTransfer = mmStackPushAligned(transferUi->stack, sizeof(PendingTransfer), _Alignof(PendingTransfer));
    Str8 remotePath = str8Concat(transferUi->stack, pending.remotePath, Str8Lit(""));
    Str8 localPath = str8Concat(transferUi->stack, pending.localPath, Str8Lit(""));
    if (addedTransfer && remotePath.size == pending.remotePath.size && localPath.size == pending.localPath.size)
    {
        pending.remotePath = remotePath;
        pending.localPath = localPath;
        *addedTransfer = pending;

        if (transferUi->lastPendingTransfer)
        {
            transferUi->lastPendingTransfer->nextPendingTransfer = addedTransfer;
        }
        else
        {
            transferUi->firstPendingTransfer = addedTransfer;
        }
        transferUi->lastPendingTransfer = addedTransfer;
    }
    else
    {
        transferUi->queueError = Str8Lit("Couldn't queue every file.");
    }
}

static void xferuiReadFolder(TransferUi* transferUi, PendingTransfer* pending)
{
    FolderTransfer folder =
    {
        .direction = pending->direction,
        .existing = pending->existing,
        .remoteName = transferUi->pendingRemoteName,
        .remotePath = pending->remotePath,
        .localPath = pending->localPath,
    };
    transferUi->folder = folder;
    transferUi->folderPendingTransfer = pending;
    transferUi->isReadingFolder = 1;
}

// NOTE: One that is there is left alone: Windows doesn't replace a file that a running upload has open.
static b32 xferuiWriteDirMarker(TransferUi* transferUi)
{
    SysFileInfo existingFile = sysGetFileInfo(transferUi->frame, transferUi->dirMarkerPath);
    if (existingFile.doesExist && !existingFile.size)
    {
        return 1;
    }

    Str8 noBytes = {0};
    return sysWriteFile(transferUi->frame, transferUi->dirMarkerPath, noBytes);
}

// NOTE: Writes the batch, from firstTransfer on, to the transfer database, minus the skipped files, up to the next folder to
// download: that one has to be read first, and xferuiUpdateFolder continues after it.
static void xferuiQueuePending(TransferUi* transferUi, PendingTransfer* firstTransfer)
{
    MemoryStack* frame = transferUi->frame;
    for (PendingTransfer* pending = firstTransfer; pending; pending = pending->nextPendingTransfer)
    {
        if (pending->isFolder)
        {
            xferuiReadFolder(transferUi, pending);
            return;
        }
        if (!pending->isSkipped)
        {
            b32 isQueued = tdbAppendPending(&transferUi->db, frame, pending->direction, pending->existing, pending->replacedVersion,
                pending->remoteName, pending->remotePath, pending->localPath, pending->size, pending->localModifiedTime100ns);
            if (isQueued)
            {
                if (transferUi->isRetrying)
                {
                    tdbRemoveFailed(&transferUi->db, pending->failedId);
                }
            }
            else
            {
                transferUi->queueError = Str8Lit("Couldn't queue every file.");
            }
        }
    }

    if (transferUi->isRetrying)
    {
        tdbTrimFailed(&transferUi->db, frame);
    }
    xferuiEndPending(transferUi);
}

static void xferuiShowFolderResult(TransferUi* transferUi, const FolderTransferResult* result)
{
    if (result->error.size)
    {
        Str8 name = xferuiGetLastLocalPathPart(transferUi->folder.localPath);
        Str8 text = str8Concat(transferUi->frame, Str8Lit("Couldn't read "), name);
        text = str8Concat(transferUi->frame, text, Str8Lit(": "));
        text = str8Concat(transferUi->frame, text, result->error);
        xferuiSetQueueError(transferUi, text);
    }
    else if (result->failedCount)
    {
        transferUi->queueError = Str8Lit("Couldn't queue every file.");
    }
}

// NOTE: Shows the overwrite prompt for the next existing target from firstTransfer on. When none is left, queues the batch.
static void xferuiContinuePending(TransferUi* transferUi, PendingTransfer* firstTransfer)
{
    transferUi->isOverwritePromptShown = 0;
    for (PendingTransfer* pending = firstTransfer; pending; pending = pending->nextPendingTransfer)
    {
        if (pending->doesTargetExist)
        {
            transferUi->promptedTransfer = pending;
            transferUi->isOverwritePromptShown = 1;
            return;
        }
    }
    xferuiQueuePending(transferUi, transferUi->firstPendingTransfer);
}

// NOTE: Looks the targets of the batch up, then asks about those that exist. xferuiUpdateChecks does the work.
static void xferuiStartChecks(TransferUi* transferUi)
{
    memset(transferUi->checks, 0, sizeof(transferUi->checks));
    transferUi->nextCheckedTransfer = transferUi->firstPendingTransfer;
    transferUi->lastCheckSeconds = 0.0;
    transferUi->isChecking = 1;
}

static void xferuiStopChecks(TransferUi* transferUi)
{
    for (u32 i = 0; i < XFERUI_MAX_CHECK_COUNT; i += 1)
    {
        if (transferUi->checks[i].id)
        {
            remoteStopJob(transferUi->frame, transferUi->checks[i].id);
        }
    }
    xferuiEndPending(transferUi);
}

static void xferuiStartCheck(Scratch scratch, const TransferRemote* remotes, u32 remoteCount, const PendingTransfer* pending,
    RemoteFileLookupJob* job)
{
    const RemoteConnection* connection = xferFindConnection(remotes, remoteCount, pending->remoteName);
    if (connection)
    {
        remoteStartFileLookup(scratch, connection, pending->remotePath, job);
    }
    else
    {
        job->isFinished = 1;
        job->error = Str8Lit("its remote was removed or renamed");
    }
}

// NOTE: Frees a finished check for the next one. A failed one shows its error. A retry leaves that transfer in Failed and goes
// on; else the batch ends, nothing of it is queued, and this returns 0.
static b32 xferuiTakeCheck(TransferUi* transferUi, u32 checkIndex)
{
    RemoteFileLookupJob* job = &transferUi->checks[checkIndex];
    if (!job->isFinished)
    {
        return 1;
    }

    PendingTransfer* pending = transferUi->checkedTransfers[checkIndex];
    if (job->error.size)
    {
        Str8 name = appGetLastPathPart(pending->remotePath);
        Str8 text = str8Concat(transferUi->frame, Str8Lit("Couldn't check "), name);
        text = str8Concat(transferUi->frame, text, Str8Lit(": "));
        text = str8Concat(transferUi->frame, text, job->error);
        xferuiSetQueueError(transferUi, text);
        RemoteFileLookupJob notStarted = {0};
        *job = notStarted;
        pending->isSkipped = 1;
        if (!transferUi->isRetrying)
        {
            xferuiStopChecks(transferUi);
            return 0;
        }
        return 1;
    }

    SysFileInfo local =
    {
        .doesExist = pending->localModifiedTime100ns != 0,
        .size = pending->size,
        .modifiedTime100ns = pending->localModifiedTime100ns,
    };
    pending->isSkipped = pending->isFromFolder && xferIsLocalFileSameAsRemote(local, job);
    pending->doesTargetExist = job->version.uploadTimeSeconds != 0 && !pending->isSkipped;
    pending->replacedVersion = job->version;
    RemoteFileLookupJob notStarted = {0};
    *job = notStarted;
    return 1;
}

static void xferuiUpdateChecks(TransferUi* transferUi, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, f64 nowSeconds)
{
    if (nowSeconds - transferUi->lastCheckSeconds < XFER_POLL_INTERVAL_SECONDS)
    {
        return;
    }
    transferUi->lastCheckSeconds = nowSeconds;

    b32 isAnyRunning = 0;
    for (u32 i = 0; i < XFERUI_MAX_CHECK_COUNT; i += 1)
    {
        RemoteFileLookupJob* job = &transferUi->checks[i];
        if (job->id)
        {
            remotePollFileLookup(scratch, job);
        }
        b32 isTaken = xferuiTakeCheck(transferUi, i);
        if (!isTaken)
        {
            return;
        }

        while (transferUi->nextCheckedTransfer && !transferUi->nextCheckedTransfer->needsCheck)
        {
            transferUi->nextCheckedTransfer = transferUi->nextCheckedTransfer->nextPendingTransfer;
        }

        if (!job->id && transferUi->nextCheckedTransfer)
        {
            PendingTransfer* pending = transferUi->nextCheckedTransfer;
            transferUi->checkedTransfers[i] = pending;
            transferUi->nextCheckedTransfer = pending->nextPendingTransfer;
            xferuiStartCheck(scratch, remotes, remoteCount, pending, job);
            isTaken = xferuiTakeCheck(transferUi, i);
            if (!isTaken)
            {
                return;
            }
        }
        isAnyRunning |= job->id != 0;
    }

    if (!isAnyRunning)
    {
        transferUi->isChecking = 0;
        xferuiContinuePending(transferUi, transferUi->firstPendingTransfer);
    }
}

// NOTE: Adds the files to upload from the folder just read to the batch.
static void xferuiAddFolderFiles(TransferUi* transferUi, const FolderTransferResult* result)
{
    MemoryStack* frame = transferUi->frame;
    const FolderTransfer* folder = &transferUi->folder;
    Str8 noPath = {0};
    PendingTransfer dirMarker =
    {
        .direction = TransferDirection_Upload,
        .remoteName = transferUi->pendingRemoteName,
        .localPath = transferUi->dirMarkerPath,
        .existing = RemoteExisting_Skip,
    };
    if (result->needsDirMarker)
    {
        dirMarker.remotePath = folderJoinPath(frame, folder->remotePath, '/', noPath, Str8Lit(".dir"));
        xferuiAddPending(transferUi, dirMarker);
    }

    for (u32 i = 0; i < result->fileCount; i += 1)
    {
        const RemoteTreeFile* file = &result->files[i];
        MemoryStackMark mark = mmStackGetMark(frame);
        if (file->isDir)
        {
            dirMarker.remotePath = folderJoinPath(frame, folder->remotePath, '/', file->path, Str8Lit("/.dir"));
            xferuiAddPending(transferUi, dirMarker);
        }
        else
        {
            PendingTransfer pending =
            {
                .direction = TransferDirection_Upload,
                .remoteName = transferUi->pendingRemoteName,
                .remotePath = folderJoinPath(frame, folder->remotePath, '/', file->path, noPath),
                .localPath = folderJoinPath(frame, folder->localPath, '\\', file->path, noPath),
                .needsCheck = file->isInS3,
                .isFromFolder = 1,
                .size = file->size,
                .localModifiedTime100ns = file->modifiedTime100ns,
            };
            xferuiAddPending(transferUi, pending);
        }

        mmStackRewind(frame, mark);
    }
}

// NOTE: Reads the folders of an upload batch one after another, from firstTransfer on; each adds its files to the end of
// the batch. Then the whole batch is checked and asked about together.
static void xferuiReadNextUploadFolder(TransferUi* transferUi, PendingTransfer* firstTransfer)
{
    for (PendingTransfer* pending = firstTransfer; pending; pending = pending->nextPendingTransfer)
    {
        if (pending->isFolder)
        {
            // NOTE: An empty folder gets this file.
            b32 isMarkerWritten = xferuiWriteDirMarker(transferUi);
            if (!isMarkerWritten)
            {
                xferuiEndPending(transferUi);
                transferUi->queueError = Str8Lit("Couldn't write the .dir file to upload.");
                return;
            }

            xferuiReadFolder(transferUi, pending);
            return;
        }
    }
    xferuiStartChecks(transferUi);
}

static void xferuiUpdateFolder(TransferUi* transferUi, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, f64 nowSeconds)
{
    FolderTransferResult result = folderUpdate(&transferUi->folder, &transferUi->db, scratch, remotes, remoteCount, nowSeconds);
    if (!result.isFinished)
    {
        return;
    }

    xferuiShowFolderResult(transferUi, &result);
    transferUi->isReadingFolder = 0;

    PendingTransfer* pendingFolder = transferUi->folderPendingTransfer;
    if (pendingFolder->direction == TransferDirection_Upload)
    {
        pendingFolder->isFolder = 0;
        pendingFolder->isSkipped = 1;

        if (!result.error.size)
        {
            xferuiAddFolderFiles(transferUi, &result);
        }
        xferuiReadNextUploadFolder(transferUi, pendingFolder->nextPendingTransfer);
        return;
    }
    xferuiQueuePending(transferUi, pendingFolder->nextPendingTransfer);
}

TransferUpdateResult xferuiUpdate(TransferUi* transferUi, const TransferRemote* remotes, u32 remoteCount, f64 nowSeconds)
{
    Scratch scratch =
    {
        .first = transferUi->frame,
        .second = transferUi->secondFrame,
    };
    TransferUpdateResult result = xferUpdate(&transferUi->manager, &transferUi->db, scratch, remotes, remoteCount, nowSeconds);
    if (transferUi->isReadingFolder)
    {
        xferuiUpdateFolder(transferUi, scratch, remotes, remoteCount, nowSeconds);
        result.isActive = 1;
    }
    else if (transferUi->isChecking)
    {
        xferuiUpdateChecks(transferUi, scratch, remotes, remoteCount, nowSeconds);
        result.isActive = 1;
    }

    if (transferUi->db.hasReadError)
    {
        transferUi->fileError = Str8Lit("Couldn't read every transfer.");
    }
    if (transferUi->db.hasWriteError)
    {
        transferUi->fileError = Str8Lit("Couldn't update the transfer files.");
    }
    return result;
}

// NOTE: One selected file goes where the save dialog says; several, or a folder, go into the folder the folder dialog
// picks.
void xferuiStartDownloads(TransferUi* transferUi, FileIndex* index, Str8 remoteName)
{
    MemoryStack* frame = transferUi->frame;
    u32 selectedCount = 0;
    FileIndexEntry* firstSelected = 0;
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        if (index->entries[i].isSelected)
        {
            firstSelected = firstSelected ? firstSelected : &index->entries[i];
            selectedCount += 1;
        }
    }
    if (!selectedCount)
    {
        return;
    }

    b32 isSingleFile = selectedCount == 1 && !firstSelected->isDir;
    Str8 chosenPath = {0};
    b32 isChosen = 0;
    if (isSingleFile)
    {
        Str8 remotePath = fiGetEntryPath(index, firstSelected);
        Str8 name = appGetLastPathPart(remotePath);
        isChosen = xferuiShowSaveDialog(transferUi, name, &chosenPath);
    }
    else
    {
        isChosen = xferuiShowFolderDialog(transferUi, &chosenPath);
    }

    b32 isStarted = 0;
    if (isChosen && chosenPath.size)
    {
        isStarted = xferuiBeginPending(transferUi, remoteName);
    }

    if (!isStarted)
    {
        return;
    }

    // NOTE: A drive's root, "C:\\", already ends with a separator.
    Str8 folder = chosenPath.data[chosenPath.size - 1] == '\\' ? chosenPath : str8Concat(frame, chosenPath, Str8Lit("\\"));

    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        FileIndexEntry* entry = &index->entries[i];
        if (!entry->isSelected)
        {
            continue;
        }

        MemoryStackMark mark = mmStackGetMark(frame);
        Str8 remotePath = fiGetEntryPath(index, entry);
        Str8 name = appGetLastPathPart(remotePath);
        Str8 localPath = isSingleFile ? chosenPath : str8Concat(frame, folder, name);
        SysFileInfo local = sysGetFileInfo(frame, localPath);
        b32 doesTargetExist = entry->isDir ? local.isFolder : local.doesExist;
        // NOTE: Nobody is asked about a folder that isn't there: a file that turns up in it anyway isn't replaced.
        RemoteExisting existing = entry->isDir && !doesTargetExist ? RemoteExisting_Fail : RemoteExisting_Overwrite;

        PendingTransfer pending =
        {
            .direction = TransferDirection_Download,
            .remoteName = transferUi->pendingRemoteName,
            .remotePath = remotePath,
            .localPath = localPath,
            .size = entry->size,
            .isFolder = entry->isDir,
            .existing = existing,
            .doesTargetExist = doesTargetExist,
        };

        xferuiAddPending(transferUi, pending);
        mmStackRewind(frame, mark);
    }
    xferuiContinuePending(transferUi, transferUi->firstPendingTransfer);
}

// NOTE: The file or folder goes into the open folder under its own name.
static void xferuiAddUpload(TransferUi* transferUi, FileIndex* index, Str8 localPath, b32 isFolder)
{
    MemoryStack* frame = transferUi->frame;
    MemoryStackMark mark = mmStackGetMark(frame);
    Str8 name = xferuiGetLastLocalPathPart(localPath);
    if (name.size)
    {
        PendingTransfer pending =
        {
            .direction = TransferDirection_Upload,
            .remoteName = transferUi->pendingRemoteName,
            .remotePath = folderJoinPath(frame, index->dirPath, '/', name, Str8Lit("")),
            .localPath = localPath,
            .isFolder = isFolder,
            .needsCheck = !isFolder,
        };
        xferuiAddPending(transferUi, pending);
    }
    else
    {
        transferUi->queueError = Str8Lit("Can't upload a whole drive.");
    }
    mmStackRewind(frame, mark);
}

void xferuiStartUploads(TransferUi* transferUi, FileIndex* index, Str8 remoteName)
{
    Str8* paths = 0;
    u32 pathCount = 0;
    b32 isStarted = xferuiShowOpenFilesDialog(transferUi, &paths, &pathCount);
    if (isStarted)
    {
        isStarted = xferuiBeginPending(transferUi, remoteName);
    }
    if (!isStarted)
    {
        return;
    }

    for (u32 i = 0; i < pathCount; i += 1)
    {
        xferuiAddUpload(transferUi, index, paths[i], 0);
    }
    xferuiReadNextUploadFolder(transferUi, transferUi->firstPendingTransfer);
}

void xferuiStartFolderUpload(TransferUi* transferUi, FileIndex* index, Str8 remoteName)
{
    Str8 path = {0};
    b32 isStarted = xferuiShowFolderDialog(transferUi, &path);
    if (isStarted)
    {
        isStarted = xferuiBeginPending(transferUi, remoteName);
    }
    if (!isStarted)
    {
        return;
    }

    xferuiAddUpload(transferUi, index, path, 1);
    xferuiReadNextUploadFolder(transferUi, transferUi->firstPendingTransfer);
}

void xferuiStartDroppedUploads(TransferUi* transferUi, FileIndex* index, Str8 remoteName, const Str8* paths, u32 pathCount)
{
    b32 isStarted = xferuiBeginPending(transferUi, remoteName);
    if (!isStarted)
    {
        return;
    }

    for (u32 i = 0; i < pathCount; i += 1)
    {
        SysFileInfo local = sysGetFileInfo(transferUi->frame, paths[i]);
        xferuiAddUpload(transferUi, index, paths[i], local.isFolder);
    }
    xferuiReadNextUploadFolder(transferUi, transferUi->firstPendingTransfer);
}

Str8 xferuiMakeDirMarkerFile(TransferUi* transferUi)
{
    Str8 path = {0};
    b32 isWritten = xferuiWriteDirMarker(transferUi);
    if (isWritten)
    {
        path = transferUi->dirMarkerPath;
    }
    return path;
}

// NOTE: Adds a failed transfer to the batch. Uploads are checked and asked about as when they were chosen: the answer was
// about another version of the file.
static void xferuiAddRetry(TransferUi* transferUi, const TransferRecord* record)
{
    MemoryStack* frame = transferUi->frame;
    MemoryStackMark mark = mmStackGetMark(frame);
    Str8 remoteName = tdbGetRemoteName(record);
    Str8 remotePath = tdbGetRemotePath(record);
    Str8 localPath = tdbGetLocalPath(record);
    b32 needsCheck = record->direction == TransferDirection_Upload && record->existing != RemoteExisting_Skip;

    PendingTransfer pending =
    {
        .direction = record->direction,
        .remoteName = str8Concat(transferUi->stack, remoteName, Str8Lit("")),
        .remotePath = remotePath,
        .localPath = localPath,
        .size = record->size,
        .existing = record->existing,
        .needsCheck = needsCheck,
        .failedId = record->id,
    };

    xferuiAddPending(transferUi, pending);
    mmStackRewind(frame, mark);
}

static void xferuiStartRetry(TransferUi* transferUi, const TransferRecord* record)
{
    Str8 noName = {0};
    b32 isStarted = xferuiBeginPending(transferUi, noName);
    if (!isStarted)
    {
        return;
    }

    transferUi->isRetrying = 1;
    xferuiAddRetry(transferUi, record);
    xferuiStartChecks(transferUi);
}

static void xferuiStartRetryAll(TransferUi* transferUi)
{
    TransferDb* db = &transferUi->db;
    MemoryStack* frame = transferUi->frame;
    Str8 noName = {0};
    b32 isStarted = xferuiBeginPending(transferUi, noName);
    if (!isStarted)
    {
        return;
    }

    transferUi->isRetrying = 1;

    TransferRecord record = {0};
    tdbRestartFailed(db);
    b32 isFound = tdbReadNextFailed(db, frame, &record);
    while (isFound)
    {
        xferuiAddRetry(transferUi, &record);
        isFound = tdbReadNextFailed(db, frame, &record);
    }
    xferuiStartChecks(transferUi);
}

// NOTE: Where the file goes, as the user knows it: the local path, or the remote one.
static Str8 xferuiGetTarget(TransferUi* transferUi, TransferDirection direction, Str8 remotePath, Str8 localPath)
{
    return direction == TransferDirection_Download ? localPath : str8Concat(transferUi->frame, Str8Lit("s3:"), remotePath);
}

static void xferuiDrawOverwritePrompt(TransferUi* transferUi, UiContext* ui)
{
    PendingTransfer* pending = transferUi->promptedTransfer;
    u32 remainingCount = 0;
    for (PendingTransfer* remainingTransfer = pending->nextPendingTransfer; remainingTransfer;
        remainingTransfer = remainingTransfer->nextPendingTransfer)
    {
        remainingCount += remainingTransfer->doesTargetExist;
    }

    f32 promptHeight = XFERUI_PROMPT_HEIGHT + (remainingCount ? APP_BUTTON_HEIGHT + UI_SPACING : 0.0f);

    uiBeginModal(ui, pending->isFolder ? Str8Lit("Folder exists") : Str8Lit("File exists"), XFERUI_PROMPT_WIDTH, promptHeight);
    uiBeginScroll(ui, Str8Lit("Prompt"), &transferUi->promptScroll, 0.0f, 0.0f, XFERUI_WINDOW_PADDING);
    Str8 message = pending->isFolder ? Str8Lit("This folder exists already. Overwrite the files that exist in it?") :
        Str8Lit("This file exists already:");
    appDrawMessage(ui, transferUi->font, message, APP_TEXT_COLOR);
    Str8 target = xferuiGetTarget(transferUi, pending->direction, pending->remotePath, pending->localPath);
    appDrawMessage(ui, transferUi->font, target, APP_TEXT_COLOR);
    if (remainingCount)
    {
        Str8 remainingText = str8Format(transferUi->frame, "%u more exist", remainingCount);
        uiBeginRow(ui);
        uiCheckbox(ui, Str8Lit("Apply to remaining"), &transferUi->shouldApplyToRemaining, XFERUI_CHECKBOX_WIDTH);
        appDrawRowText(ui, transferUi->font, remainingText, TextAlign_Left, 0.0f, APP_BUTTON_HEIGHT, APP_TEXT_COLOR);
        uiEndRow(ui);
    }

    uiBeginRow(ui);
    b32 shouldOverwrite = uiButton(ui, Str8Lit("Overwrite"), XFERUI_WIDE_BUTTON_WIDTH);
    b32 shouldSkip = uiButton(ui, Str8Lit("Skip"), XFERUI_BUTTON_WIDTH);
    b32 shouldCancelAll = uiButton(ui, Str8Lit("Cancel all"), XFERUI_WIDE_BUTTON_WIDTH);
    uiEndRow(ui);
    uiEndScroll(ui);
    uiEndModal(ui);

    if (shouldOverwrite || shouldSkip)
    {
        b32 isForRemaining = remainingCount && transferUi->shouldApplyToRemaining;
        PendingTransfer* firstUnansweredTransfer = isForRemaining ? 0 : pending->nextPendingTransfer;
        for (PendingTransfer* answeredTransfer = pending; answeredTransfer != firstUnansweredTransfer;
            answeredTransfer = answeredTransfer->nextPendingTransfer)
        {
            if (answeredTransfer->doesTargetExist)
            {
                answeredTransfer->isSkipped = shouldSkip && !answeredTransfer->isFolder;
                answeredTransfer->existing = shouldSkip ? RemoteExisting_Skip : answeredTransfer->existing;
                answeredTransfer->doesTargetExist = 0;
            }
        }
        xferuiContinuePending(transferUi, firstUnansweredTransfer);
    }
    else if (shouldCancelAll)
    {
        xferuiEndPending(transferUi);
    }
}

static void xferuiDrawReadingFolder(TransferUi* transferUi, UiContext* ui)
{
    const FolderTransfer* folder = &transferUi->folder;
    Str8 path = folder->direction == TransferDirection_Upload ? folder->localPath :
        str8Concat(transferUi->frame, Str8Lit("s3:"), folder->remotePath);

    uiBeginModal(ui, Str8Lit("Reading folder"), XFERUI_PROMPT_WIDTH, XFERUI_WAIT_HEIGHT);
    uiBeginScroll(ui, Str8Lit("Reading"), &transferUi->readingScroll, 0.0f, 0.0f, XFERUI_WINDOW_PADDING);
    appDrawMessage(ui, transferUi->font, path, APP_TEXT_COLOR);
    b32 shouldCancel = uiButton(ui, Str8Lit("Cancel"), XFERUI_BUTTON_WIDTH);
    uiEndScroll(ui);
    uiEndModal(ui);

    if (shouldCancel)
    {
        folderCancel(&transferUi->folder, transferUi->frame);
        xferuiEndPending(transferUi);
    }
}

static void xferuiDrawChecking(TransferUi* transferUi, UiContext* ui)
{
    uiBeginModal(ui, Str8Lit("Checking files"), XFERUI_PROMPT_WIDTH, XFERUI_WAIT_HEIGHT);
    uiBeginScroll(ui, Str8Lit("Checking"), &transferUi->checkingScroll, 0.0f, 0.0f, XFERUI_WINDOW_PADDING);
    appDrawMessage(ui, transferUi->font, Str8Lit("Looking for files that exist in S3 already."), APP_TEXT_COLOR);
    b32 shouldCancel = uiButton(ui, Str8Lit("Cancel"), XFERUI_BUTTON_WIDTH);
    uiEndScroll(ui);
    uiEndModal(ui);

    if (shouldCancel)
    {
        xferuiStopChecks(transferUi);
    }
}

// NOTE: Always at the bottom: how many slots are filled and the Transfers button.
void xferuiDrawBar(TransferUi* transferUi, UiContext* ui)
{
    Str8 slotText = str8Format(transferUi->frame, "%u of %u transfer slots", transferUi->manager.usedSlotCount, XFER_SLOT_COUNT);
    uiBeginRow(ui);
    appDrawRowText(ui, transferUi->font, slotText, TextAlign_Left, XFERUI_BAR_TEXT_WIDTH, APP_BUTTON_HEIGHT, APP_TEXT_COLOR);
    // NOTE: Not "Transfers": that is the window's id.
    b32 isTransfersClicked = uiButton(ui, Str8Lit("Transfers..."), XFERUI_BAR_BUTTON_WIDTH);
    if (isTransfersClicked)
    {
        transferUi->areTransfersShown = 1;
    }

    if (transferUi->manager.isPaused)
    {
        appDrawRowText(ui, transferUi->font, Str8Lit("Paused"), TextAlign_Left, XFERUI_PAUSED_WIDTH, APP_BUTTON_HEIGHT, APP_TEXT_COLOR);
    }

    if (transferUi->queueError.size || transferUi->fileError.size)
    {
        Str8 separator = transferUi->queueError.size && transferUi->fileError.size ? Str8Lit(" ") : Str8Lit("");
        Str8 queueErrorPart = str8Concat(transferUi->frame, transferUi->queueError, separator);
        Str8 error = str8Concat(transferUi->frame, queueErrorPart, transferUi->fileError);
        appDrawRowText(ui, transferUi->font, error, TextAlign_Left, 0.0f, APP_BUTTON_HEIGHT, APP_ERROR_COLOR);
    }
    uiEndRow(ui);
}

// NOTE: The cells every tab starts a row with. The target takes the width left before the row's other cells.
static void xferuiDrawPathCells(TransferUi* transferUi, UiContext* ui, TransferRecord* record, f32 otherCellsWidth)
{
    Str8 remotePath = tdbGetRemotePath(record);
    Str8 localPath = tdbGetLocalPath(record);
    b32 isDownload = record->direction == TransferDirection_Download;

    Str8 name = appGetLastPathPart(remotePath);
    Str8 target = xferuiGetTarget(transferUi, record->direction, remotePath, localPath);
    appDrawCell(ui, transferUi->font, 0, isDownload ? Str8Lit("Down") : Str8Lit("Up"), TextAlign_Left, XFERUI_DIRECTION_WIDTH, APP_BUTTON_HEIGHT);
    appDrawCell(ui, transferUi->font, 1, name, TextAlign_Left, XFERUI_NAME_WIDTH, APP_BUTTON_HEIGHT);
    f32 remainingWidth = uiGetRemainingLayoutWidth(ui);
    f32 targetWidth = fMax(remainingWidth - otherCellsWidth, 1.0f);
    appDrawCell(ui, transferUi->font, 2, target, TextAlign_Left, targetWidth, APP_BUTTON_HEIGHT);
}

// NOTE: Reads the open tab's transfers again only when the tab or they changed.
static void xferuiLoadFinished(TransferUi* transferUi)
{
    TransferDb* db = &transferUi->db;
    b32 isDone = transferUi->tab == TransferTab_Done;
    u32 changeCount = isDone ? db->doneChangeCount : db->failedChangeCount;
    if (transferUi->finishedTab == transferUi->tab && transferUi->finishedChangeCount == changeCount)
    {
        return;
    }

    transferUi->finishedTab = transferUi->tab;
    transferUi->finishedChangeCount = changeCount;
    if (isDone)
    {
        transferUi->finishedCount = tdbReadLatestDone(db, transferUi->frame, transferUi->finishedRecords, XFERUI_MAX_FINISHED_COUNT);
    }
    else
    {
        transferUi->finishedCount = tdbReadLatestFailed(db, transferUi->frame, transferUi->finishedRecords, XFERUI_MAX_FINISHED_COUNT);
    }
}

static void xferuiDrawPendingRows(TransferUi* transferUi, UiContext* ui, UiList list)
{
    TransferManager* manager = &transferUi->manager;
    TextFont* font = transferUi->font;
    MemoryStack* frame = transferUi->frame;
    u32 canceledIndex = manager->usedSlotCount;
    f32 otherCellsWidth = XFERUI_PROGRESS_WIDTH + APP_SIZE_WIDTH + XFERUI_STATE_WIDTH + XFERUI_CANCEL_WIDTH + 4.0f * UI_SPACING;
    for (u32 i = list.first; i < list.end; i += 1)
    {
        TransferRecord* slot = &manager->slots[(manager->firstSlot + i) % XFER_SLOT_COUNT];
        uiPushIndex(ui, i);
        uiBeginRow(ui);

        xferuiDrawPathCells(transferUi, ui, slot, otherCellsWidth);
        Str8 sizeText = appFormatSize(frame, slot->size);
        Str8 speedText = {0};
        Str8 stateName = Str8Lit("queued");

        if (!i && manager->jobId)
        {
            Str8 doneText = appFormatSize(frame, manager->bytesDone);
            doneText = str8Concat(frame, doneText, Str8Lit(" of "));
            Str8 bytesPerSecondText = appFormatSize(frame, manager->bytesPerSecond);
            sizeText = str8Concat(frame, doneText, sizeText);
            speedText = str8Concat(frame, bytesPerSecondText, Str8Lit("/s"));
            if (manager->isCanceling)
            {
                stateName = Str8Lit("canceling");
            }
            else if (manager->isStoppingForPause)
            {
                stateName = Str8Lit("stopping");
            }
            else
            {
                stateName = Str8Lit("running");
            }
        }

        appDrawCell(ui, font, 3, sizeText, TextAlign_Right, XFERUI_PROGRESS_WIDTH, APP_BUTTON_HEIGHT);
        appDrawCell(ui, font, 4, speedText, TextAlign_Right, APP_SIZE_WIDTH, APP_BUTTON_HEIGHT);
        appDrawCell(ui, font, 5, stateName, TextAlign_Left, XFERUI_STATE_WIDTH, APP_BUTTON_HEIGHT);
        b32 isCancelClicked = uiButton(ui, Str8Lit("Cancel"), XFERUI_CANCEL_WIDTH);
        if (isCancelClicked)
        {
            canceledIndex = i;
        }

        uiEndRow(ui);
        uiPopId(ui);
    }

    // NOTE: After the rows: it moves the ones behind it up.
    if (canceledIndex < manager->usedSlotCount)
    {
        xferCancel(manager, &transferUi->db, frame, canceledIndex);
    }
}

static void xferuiDrawDoneRows(TransferUi* transferUi, UiContext* ui, UiList list)
{
    for (u32 i = list.first; i < list.end; i += 1)
    {
        uiPushIndex(ui, i);
        TransferRecord* record = &transferUi->finishedRecords[i];

        uiBeginRow(ui);
        xferuiDrawPathCells(transferUi, ui, record, APP_SIZE_WIDTH + XFERUI_STATE_WIDTH + 2.0f * UI_SPACING);
        Str8 sizeText = appFormatSize(transferUi->frame, record->size);
        appDrawCell(ui, transferUi->font, 3, sizeText, TextAlign_Right, APP_SIZE_WIDTH, APP_BUTTON_HEIGHT);
        appDrawCell(ui, transferUi->font, 4, Str8Lit("done"), TextAlign_Left, XFERUI_STATE_WIDTH, APP_BUTTON_HEIGHT);
        uiEndRow(ui);
        uiPopId(ui);
    }
}

static void xferuiDrawFailedRows(TransferUi* transferUi, UiContext* ui, UiList list)
{
    const TransferRecord* retriedRecord = 0;
    for (u32 i = list.first; i < list.end; i += 1)
    {
        uiPushIndex(ui, i);
        TransferRecord* record = &transferUi->finishedRecords[i / XFERUI_FAILED_LINE_COUNT];
        uiBeginRow(ui);

        if (i % XFERUI_FAILED_LINE_COUNT)
        {
            Str8 error = tdbGetError(record);
            Str8 noText = {0};
            appDrawCell(ui, transferUi->font, 0, noText, TextAlign_Left, XFERUI_DIRECTION_WIDTH, APP_BUTTON_HEIGHT);
            appDrawRowText(ui, transferUi->font, error, TextAlign_Left, 0.0f, APP_BUTTON_HEIGHT, APP_ERROR_COLOR);
        }
        else
        {
            xferuiDrawPathCells(transferUi, ui, record, APP_SIZE_WIDTH + XFERUI_RETRY_WIDTH + 2.0f * UI_SPACING);
            Str8 sizeText = appFormatSize(transferUi->frame, record->size);
            appDrawCell(ui, transferUi->font, 3, sizeText, TextAlign_Right, APP_SIZE_WIDTH, APP_BUTTON_HEIGHT);
            b32 isRetryClicked = uiButton(ui, Str8Lit("Retry"), XFERUI_RETRY_WIDTH);
            if (isRetryClicked)
            {
                retriedRecord = record;
            }
        }

        uiEndRow(ui);
        uiPopId(ui);
    }

    if (retriedRecord)
    {
        xferuiStartRetry(transferUi, retriedRecord);
    }
}

static void xferuiDrawTransfers(TransferUi* transferUi, UiContext* ui)
{
    uiBeginModal(ui, Str8Lit("Transfers"), XFERUI_WINDOW_WIDTH, XFERUI_WINDOW_HEIGHT);
    const Str8 tabNames[TransferTab_Count] =
    {
        [TransferTab_Pending] = Str8Lit("Pending"),
        [TransferTab_Done] = Str8Lit("Done"),
        [TransferTab_Failed] = Str8Lit("Failed"),
    };

    uiTabs(ui, tabNames, ArrayCount(tabNames), &transferUi->tab);
    u32 rowCount = transferUi->manager.usedSlotCount;
    if (transferUi->tab != TransferTab_Pending)
    {
        xferuiLoadFinished(transferUi);
        rowCount = transferUi->finishedCount;
        rowCount *= transferUi->tab == TransferTab_Failed ? XFERUI_FAILED_LINE_COUNT : 1;
    }

    // NOTE: Inside the padding the body scroll has no height limit to measure: take the panel's.
    f32 footerHeight = APP_BUTTON_HEIGHT + UI_SPACING;
    f32 remainingHeight = uiGetRemainingLayoutHeight(ui);
    f32 listHeight = fMax(remainingHeight - 2.0f * XFERUI_WINDOW_PADDING - footerHeight, APP_BUTTON_HEIGHT);
    uiBeginScroll(ui, Str8Lit("Transfers body"), &transferUi->transfersBodyScroll, 0.0f, 0.0f, XFERUI_WINDOW_PADDING);
    uiBeginScroll(ui, Str8Lit("Transfer list"), &transferUi->transferListScroll[transferUi->tab], 0.0f, listHeight, 0.0f);
    if (!rowCount)
    {
        appDrawMessage(ui, transferUi->font, Str8Lit("No transfers."), APP_TEXT_COLOR);
    }

    UiList list = uiBeginList(ui, rowCount, APP_BUTTON_HEIGHT);
    if (transferUi->tab == TransferTab_Pending)
    {
        xferuiDrawPendingRows(transferUi, ui, list);
    }
    else if (transferUi->tab == TransferTab_Done)
    {
        xferuiDrawDoneRows(transferUi, ui, list);
    }
    else
    {
        xferuiDrawFailedRows(transferUi, ui, list);
    }
    uiEndList(ui, list);
    uiEndScroll(ui);

    uiBeginRow(ui);
    if (transferUi->tab == TransferTab_Pending)
    {
        b32 isCancelAllClicked = uiButton(ui, Str8Lit("Cancel all"), XFERUI_WIDE_BUTTON_WIDTH);
        if (isCancelAllClicked)
        {
            xferCancelAll(&transferUi->manager, &transferUi->db, transferUi->frame);
        }

        b32 isPaused = transferUi->manager.isPaused;
        b32 isPauseClicked = uiButton(ui, isPaused ? Str8Lit("Resume") : Str8Lit("Pause"), XFERUI_BUTTON_WIDTH);
        if (isPauseClicked && isPaused)
        {
            xferResume(&transferUi->manager);
        }
        else if (isPauseClicked)
        {
            xferPause(&transferUi->manager, transferUi->frame);
        }
    }
    else
    {
        if (transferUi->tab == TransferTab_Failed)
        {
            b32 isRetryAllClicked = uiButton(ui, Str8Lit("Retry all"), XFERUI_RETRY_ALL_WIDTH);
            if (isRetryAllClicked)
            {
                xferuiStartRetryAll(transferUi);
            }
        }
        b32 isClearClicked = uiButton(ui, Str8Lit("Clear"), XFERUI_BUTTON_WIDTH);
        if (isClearClicked)
        {
            if (transferUi->tab == TransferTab_Done)
            {
                tdbClearDone(&transferUi->db);
            }
            else
            {
                tdbClearFailed(&transferUi->db);
            }
        }
    }

    b32 isCloseClicked = uiButton(ui, Str8Lit("Close"), XFERUI_BUTTON_WIDTH);
    if (isCloseClicked)
    {
        transferUi->areTransfersShown = 0;
    }

    uiEndRow(ui);
    uiEndScroll(ui);
    uiEndModal(ui);
}

b32 xferuiIsWindowOpen(const TransferUi* transferUi)
{
    return transferUi->isOverwritePromptShown || transferUi->isReadingFolder || transferUi->isChecking || transferUi->areTransfersShown;
}

void xferuiDrawWindow(TransferUi* transferUi, UiContext* ui)
{
    if (transferUi->isOverwritePromptShown)
    {
        xferuiDrawOverwritePrompt(transferUi, ui);
    }
    else if (transferUi->isReadingFolder)
    {
        xferuiDrawReadingFolder(transferUi, ui);
    }
    else if (transferUi->isChecking)
    {
        xferuiDrawChecking(transferUi, ui);
    }
    else
    {
        xferuiDrawTransfers(transferUi, ui);
    }
}

#undef MM_SCOPE_NAME
