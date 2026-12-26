#define MM_SCOPE_NAME "Transfer"

#include "TransferUi.h"
#include "AppUi.h"
#include "Strings.h"
#include "Utf8.h"

#include <string.h>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#endif
#include <stb/stb_sprintf.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

// NOTE: A transfer of the batch the user just chose, held until the overwrite prompt has answered for every
// existing target.
typedef struct PendingTransfer
{
    TransferDirection direction;
    Str32 remotePath;
    Str32 localPath;
    uptr size;
    b32 doesTargetExist; // NOTE: Cleared once the prompt answers for it.
    b32 isSkipped;
} PendingTransfer;

typedef enum TransferTab
{
    TransferTab_Pending,
    TransferTab_Done,
    TransferTab_Failed,
    TransferTab_Count
} TransferTab;

#define XFERUI_MAX_FINISHED_COUNT 128
#define XFERUI_PROGRESS_WIDTH 140.0f
#define XFERUI_STATE_WIDTH 70.0f
#define XFERUI_CANCEL_WIDTH 60.0f

struct TransferUi
{
    MemoryStack* permanent; // NOTE: Holds the picked files from pendingStart on, while there are any.
    // NOTE: Both rewound by the app after every update.
    MemoryStack* frame;
    MemoryStack* secondFrame;
    ScriptRunner* runner;
    b32 isScript;
    TextFont* font;

    TransferDb db;
    TransferManager manager;
    Str8 dirMarkerPath; // NOTE: A zero-byte file beside the exe, uploaded as a folder's ".dir".
    Str32 queueError; // NOTE: From the last pick. The next one clears it.
    Str32 fileError; // NOTE: Stays until the app exits.
    b32 areTransfersShown;
    u32 tab; // NOTE: A TransferTab.
    UiScroll transferListScroll[TransferTab_Count];
    // NOTE: The Done or Failed tab's rows, newest first, as read from its file when it had finishedFileSize bytes.
    TransferRecord finishedRecords[XFERUI_MAX_FINISHED_COUNT];
    u32 finishedCount;
    u32 finishedTab; // NOTE: A TransferTab, TransferTab_Pending before the first read.
    uptr finishedFileSize;
    UiScroll transfersBodyScroll; // NOTE: Only pads the Transfers window; it never scrolls.
    UiScroll promptScroll; // NOTE: Only pads the overwrite prompt.
    MemoryStackMark pendingStart;
    PendingTransfer* pendingTransfers;
    u32 pendingTransferCount;
    u32 promptedTransferIndex; // NOTE: The pending transfer the overwrite prompt asks about.
    Str32 pendingRemoteName;
    Str32 pendingDirMarkerPath; // NOTE: The ".dir" an upload batch adds to its folder with the first file it sends.
    b32 isOverwritePromptShown;
    b32 shouldApplyToRemaining;
};

TransferUi* xferuiCreate(MemoryStack* permanent, Scratch scratch, ScriptRunner* runner, b32 isScript,
    TextFont* font, Str8 exeDirectory)
{
    mmStackGetMarkNamed(permanent, "transfers");
    TransferUi* transferUi = mmStackPush(permanent, sizeof(TransferUi));
    Str8 pendingPath = str8Concat(permanent, exeDirectory, isScript ? Str8Lit("pending-test.jsonl") : Str8Lit("pending.jsonl"));
    Str8 donePath = str8Concat(permanent, exeDirectory, isScript ? Str8Lit("done-test.jsonl") : Str8Lit("done.jsonl"));
    Str8 failedPath = str8Concat(permanent, exeDirectory, isScript ? Str8Lit("failed-test.jsonl") : Str8Lit("failed.jsonl"));
    Str8 dirMarkerPath = str8Concat(permanent, exeDirectory, Str8Lit("dir-marker"));
    if (!transferUi || !pendingPath.data || !donePath.data || !failedPath.data || !dirMarkerPath.data)
    {
        return 0;
    }

    memset(transferUi, 0, sizeof(*transferUi));
    transferUi->permanent = permanent;
    transferUi->frame = scratch.first;
    transferUi->secondFrame = scratch.second;
    transferUi->runner = runner;
    transferUi->isScript = isScript;
    transferUi->font = font;
    transferUi->dirMarkerPath = dirMarkerPath;
    if (!tdbOpen(&transferUi->db, transferUi->frame, pendingPath, donePath, failedPath))
    {
        transferUi->fileError = Str32Lit("Couldn't open the transfer files.");
    }
    return transferUi;
}

TransferUpdateResult xferuiUpdate(TransferUi* transferUi, const TransferRemote* remotes, u32 remoteCount, f64 now)
{
    Scratch scratch =
    {
        .first = transferUi->frame,
        .second = transferUi->secondFrame,
    };
    TransferUpdateResult result = xferUpdate(&transferUi->manager, &transferUi->db, scratch, remotes, remoteCount, now);
    if (transferUi->db.hasReadError)
    {
        transferUi->fileError = Str32Lit("Couldn't read every transfer.");
    }
    if (transferUi->db.hasWriteError)
    {
        transferUi->fileError = Str32Lit("Couldn't update the transfer files.");
    }
    return result;
}

// NOTE: The last part of a local path: "b.txt" of "C:\\a\\b.txt".
static Str32 xferuiGetLastLocalPathPart(Str32 path)
{
    Str32 name = path;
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
    transferUi->pendingTransferCount = 0;
    transferUi->isOverwritePromptShown = 0;
    mmStackRewind(transferUi->permanent, transferUi->pendingStart);
}

// NOTE: Room for a batch of count transfers on the permanent stack, until xferuiEndPending.
static b32 xferuiBeginPending(TransferUi* transferUi, u32 count, Str32 remoteName)
{
    Assert(!transferUi->pendingTransferCount); // NOTE: The prompt is modal: no new pick while a batch waits.
    transferUi->pendingStart = mmStackGetMarkNamed(transferUi->permanent, "picked files");
    transferUi->promptedTransferIndex = 0;
    transferUi->shouldApplyToRemaining = 0;
    Str32 noPath = {0};
    transferUi->pendingDirMarkerPath = noPath;
    transferUi->queueError = noPath;
    transferUi->pendingTransfers = mmStackPushAligned(transferUi->permanent, count * sizeof(PendingTransfer), _Alignof(PendingTransfer));
    transferUi->pendingRemoteName = appJoinText(transferUi->permanent, remoteName, Str32Lit(""));
    if (!transferUi->pendingTransfers || transferUi->pendingRemoteName.size != remoteName.size)
    {
        xferuiEndPending(transferUi);
        transferUi->queueError = Str32Lit("Couldn't queue every file.");
        return 0;
    }
    return 1;
}

// NOTE: Copies the paths onto the permanent stack. The caller made room for it with xferuiBeginPending.
static void xferuiAddPending(TransferUi* transferUi, TransferDirection direction, Str32 remotePath, Str32 localPath, uptr size, b32 doesTargetExist)
{
    PendingTransfer pending =
    {
        .direction = direction,
        .remotePath = appJoinText(transferUi->permanent, remotePath, Str32Lit("")),
        .localPath = appJoinText(transferUi->permanent, localPath, Str32Lit("")),
        .size = size,
        .doesTargetExist = doesTargetExist,
    };
    if (pending.remotePath.size == remotePath.size && pending.localPath.size == localPath.size)
    {
        transferUi->pendingTransfers[transferUi->pendingTransferCount] = pending;
        transferUi->pendingTransferCount += 1;
    }
    else
    {
        transferUi->queueError = Str32Lit("Couldn't queue every file.");
    }
}

// NOTE: Shows the overwrite prompt for the next existing target. When none is left, writes the batch to the
// transfer database, minus the skipped files, and the folder's ".dir" when a file goes.
static void xferuiContinuePending(TransferUi* transferUi)
{
    while (transferUi->promptedTransferIndex < transferUi->pendingTransferCount)
    {
        if (transferUi->pendingTransfers[transferUi->promptedTransferIndex].doesTargetExist)
        {
            transferUi->isOverwritePromptShown = 1;
            return;
        }
        transferUi->promptedTransferIndex += 1;
    }
    MemoryStack* frame = transferUi->frame;
    b32 isAnyQueued = 0;
    for (u32 i = 0; i < transferUi->pendingTransferCount; i += 1)
    {
        PendingTransfer* pending = &transferUi->pendingTransfers[i];
        if (pending->isSkipped)
        {
            continue;
        }
        if (tdbAppendPending(&transferUi->db, frame, pending->direction, transferUi->pendingRemoteName, pending->remotePath,
                pending->localPath, pending->size))
        {
            isAnyQueued = 1;
        }
        else
        {
            transferUi->queueError = Str32Lit("Couldn't queue every file.");
        }
    }
    Str8 noBytes = {0};
    if (isAnyQueued && transferUi->pendingDirMarkerPath.size)
    {
        if (!sysWriteFile(frame, transferUi->dirMarkerPath, noBytes) ||
            !tdbAppendPending(&transferUi->db, frame, TransferDirection_Upload, transferUi->pendingRemoteName, transferUi->pendingDirMarkerPath,
                utf8ToStr32(frame, transferUi->dirMarkerPath), 0))
        {
            transferUi->queueError = Str32Lit("Couldn't queue the folder's .dir.");
        }
    }
    xferuiEndPending(transferUi);
}

// NOTE: One selected file goes where the save dialog says; several go into the folder the folder dialog picks.
void xferuiStartDownloads(TransferUi* transferUi, FileIndex* index, Str32 remoteName)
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
    Str8 chosenPath = {0};
    b32 isChosen = 0;
    if (selectedCount == 1)
    {
        Str32 name = appGetLastPathPart(fiGetEntryPath(index, firstSelected));
        isChosen = xferuiShowSaveDialog(transferUi, utf8FromStr32(frame, name), &chosenPath);
    }
    else
    {
        isChosen = xferuiShowFolderDialog(transferUi, &chosenPath);
    }
    Str32 chosen = utf8ToStr32(frame, chosenPath);
    if (!isChosen || !chosen.size || !xferuiBeginPending(transferUi, selectedCount, remoteName))
    {
        return;
    }
    // NOTE: A drive's root, "C:\\", already ends with a separator.
    Str32 folder = chosen.data[chosen.size - 1] == '\\' ? chosen : appJoinText(frame, chosen, Str32Lit("\\"));
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        FileIndexEntry* entry = &index->entries[i];
        if (!entry->isSelected)
        {
            continue;
        }
        MemoryStackMark mark = mmStackGetMark(frame);
        Str32 remotePath = fiGetEntryPath(index, entry);
        Str32 localPath = selectedCount == 1 ? chosen : appJoinText(frame, folder, appGetLastPathPart(remotePath));
        SysFileInfo localFile = sysGetFileInfo(frame, utf8FromStr32(frame, localPath));
        xferuiAddPending(transferUi, TransferDirection_Download, remotePath, localPath, entry->size, localFile.doesExist);
        mmStackRewind(frame, mark);
    }
    xferuiContinuePending(transferUi);
}

static b32 xferuiHasFileNamed(FileIndex* index, Str32 name)
{
    for (u32 i = 0; i < index->entryCount; i += 1)
    {
        FileIndexEntry* entry = &index->entries[i];
        if (!entry->isDir && str32Equals(appGetLastPathPart(fiGetEntryPath(index, entry)), name))
        {
            return 1;
        }
    }
    return 0;
}

// NOTE: The chosen files go into the open folder. A folder without its ".dir" gets one with them.
void xferuiStartUploads(TransferUi* transferUi, FileIndex* index, Str32 remoteName)
{
    MemoryStack* frame = transferUi->frame;
    Str8* paths = 0;
    u32 pathCount = 0;
    if (!xferuiShowOpenFilesDialog(transferUi, &paths, &pathCount) || !xferuiBeginPending(transferUi, pathCount, remoteName))
    {
        return;
    }
    Str32 dirPrefix = appJoinText(frame, index->dirPath, Str32Lit("/"));
    if (!index->hasDirMarker)
    {
        transferUi->pendingDirMarkerPath = appJoinText(transferUi->permanent, dirPrefix, Str32Lit(".dir"));
    }
    for (u32 i = 0; i < pathCount; i += 1)
    {
        MemoryStackMark mark = mmStackGetMark(frame);
        Str32 localPath = utf8ToStr32(frame, paths[i]);
        Str32 name = xferuiGetLastLocalPathPart(localPath);
        SysFileInfo localFile = sysGetFileInfo(frame, paths[i]);
        xferuiAddPending(transferUi, TransferDirection_Upload, appJoinText(frame, dirPrefix, name), localPath, localFile.size, xferuiHasFileNamed(index, name));
        mmStackRewind(frame, mark);
    }
    xferuiContinuePending(transferUi);
}

// NOTE: Where the file goes, as the user knows it: the local path, or the remote one.
static Str32 xferuiGetTarget(TransferUi* transferUi, TransferDirection direction, Str32 remotePath, Str32 localPath)
{
    return direction == TransferDirection_Download ? localPath : appJoinText(transferUi->frame, Str32Lit("s3:"), remotePath);
}

static void xferuiDrawOverwritePrompt(TransferUi* transferUi, UiContext* ui)
{
    PendingTransfer* pending = &transferUi->pendingTransfers[transferUi->promptedTransferIndex];
    u32 remainingCount = 0;
    for (u32 i = transferUi->promptedTransferIndex + 1; i < transferUi->pendingTransferCount; i += 1)
    {
        remainingCount += transferUi->pendingTransfers[i].doesTargetExist;
    }
    // NOTE: Room for the title, two lines of text, the buttons and the padding; the checkbox row adds one more.
    f32 promptHeight = 160.0f + (remainingCount ? APP_BUTTON_HEIGHT + UI_SPACING : 0.0f);
    uiBeginModal(ui, Str32Lit("File exists"), 520.0f, promptHeight);
    uiBeginScroll(ui, Str32Lit("Prompt"), &transferUi->promptScroll, 0, 0, 12.0f);
    appDrawMessage(ui, transferUi->font, Str32Lit("This file exists already:"), APP_TEXT_COLOR);
    appDrawMessage(ui, transferUi->font, xferuiGetTarget(transferUi, pending->direction, pending->remotePath, pending->localPath), APP_TEXT_COLOR);
    if (remainingCount)
    {
        char text[64];
        i32 length = stbsp_snprintf(text, sizeof(text), "%u more exist", remainingCount);
        uiBeginRow(ui);
        uiCheckbox(ui, Str32Lit("Apply to remaining"), &transferUi->shouldApplyToRemaining, 180.0f);
        appDrawRowText(ui, transferUi->font, appConvertAsciiToStr32(transferUi->frame, text, length), TextAlign_Left, 0, APP_BUTTON_HEIGHT, APP_TEXT_COLOR);
        uiEndRow(ui);
    }
    uiBeginRow(ui);
    b32 shouldOverwrite = uiButton(ui, Str32Lit("Overwrite"), 90.0f);
    b32 shouldSkip = uiButton(ui, Str32Lit("Skip"), 72.0f);
    b32 shouldCancelAll = uiButton(ui, Str32Lit("Cancel all"), 90.0f);
    uiEndRow(ui);
    uiEndScroll(ui);
    uiEndModal(ui);
    if (shouldOverwrite || shouldSkip)
    {
        u32 answeredEnd = remainingCount && transferUi->shouldApplyToRemaining ? transferUi->pendingTransferCount : transferUi->promptedTransferIndex + 1;
        for (u32 i = transferUi->promptedTransferIndex; i < answeredEnd; i += 1)
        {
            PendingTransfer* answered = &transferUi->pendingTransfers[i];
            answered->isSkipped = answered->doesTargetExist && shouldSkip;
            answered->doesTargetExist = 0;
        }
        xferuiContinuePending(transferUi);
    }
    else if (shouldCancelAll)
    {
        xferuiEndPending(transferUi);
    }
}

// NOTE: Always at the bottom: how many slots are filled and the Transfers button.
void xferuiDrawBar(TransferUi* transferUi, UiContext* ui)
{
    char text[64];
    i32 length = stbsp_snprintf(text, sizeof(text), "%u of %u transfer slots", transferUi->manager.usedSlotCount, XFER_SLOT_COUNT);
    uiBeginRow(ui);
    appDrawRowText(ui, transferUi->font, appConvertAsciiToStr32(transferUi->frame, text, length), TextAlign_Left, 180.0f, APP_BUTTON_HEIGHT, APP_TEXT_COLOR);
    // NOTE: Not "Transfers": that is the window's id.
    if (uiButton(ui, Str32Lit("Transfers..."), 100.0f))
    {
        transferUi->areTransfersShown = 1;
    }
    if (transferUi->queueError.size || transferUi->fileError.size)
    {
        Str32 separator = transferUi->queueError.size && transferUi->fileError.size ? Str32Lit(" ") : Str32Lit("");
        Str32 error = appJoinText(transferUi->frame, appJoinText(transferUi->frame, transferUi->queueError, separator), transferUi->fileError);
        appDrawRowText(ui, transferUi->font, error, TextAlign_Left, 0, APP_BUTTON_HEIGHT, APP_ERROR_COLOR);
    }
    uiEndRow(ui);
}

// NOTE: The cells every tab starts a row with. The target takes the width left before the row's other cells.
static void xferuiDrawPathCells(TransferUi* transferUi, UiContext* ui, TransferRecord* record, f32 otherCellsWidth)
{
    Str32 remotePath = utf8ToStr32(transferUi->frame, tdbGetRemotePath(record));
    Str32 localPath = utf8ToStr32(transferUi->frame, tdbGetLocalPath(record));
    b32 isDownload = record->direction == TransferDirection_Download;
    appDrawCell(ui, transferUi->font, 0, isDownload ? Str32Lit("Down") : Str32Lit("Up"), TextAlign_Left, 40.0f, APP_BUTTON_HEIGHT);
    appDrawCell(ui, transferUi->font, 1, appGetLastPathPart(remotePath), TextAlign_Left, 150.0f, APP_BUTTON_HEIGHT);
    f32 targetWidth = fMax(uiGetRemainingLayoutWidth(ui) - otherCellsWidth, 1.0f);
    appDrawCell(ui, transferUi->font, 2, xferuiGetTarget(transferUi, record->direction, remotePath, localPath), TextAlign_Left, targetWidth, APP_BUTTON_HEIGHT);
}

// NOTE: Reads the open tab's file again only when the tab changed, or the file grew or was cleared.
static void xferuiLoadFinished(TransferUi* transferUi)
{
    TransferDb* db = &transferUi->db;
    b32 isDone = transferUi->tab == TransferTab_Done;
    uptr fileSize = isDone ? db->done.size : db->failed.size;
    if (transferUi->finishedTab == transferUi->tab && transferUi->finishedFileSize == fileSize)
    {
        return;
    }

    transferUi->finishedTab = transferUi->tab;
    transferUi->finishedFileSize = fileSize;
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
    for (u32 i = list.first; i < list.end; i += 1)
    {
        TransferRecord* slot = &manager->slots[(manager->firstSlot + i) % XFER_SLOT_COUNT];
        uiPushIndex(ui, i);
        uiBeginRow(ui);
        xferuiDrawPathCells(transferUi, ui, slot, XFERUI_PROGRESS_WIDTH + APP_SIZE_WIDTH + XFERUI_STATE_WIDTH + XFERUI_CANCEL_WIDTH + 4.0f * UI_SPACING);
        Str32 sizeText = appFormatSize(frame, slot->size);
        Str32 speedText = {0};
        Str32 stateName = Str32Lit("queued");
        if (!i && manager->jobId)
        {
            sizeText = appJoinText(frame, appJoinText(frame, appFormatSize(frame, manager->bytesDone), Str32Lit(" of ")), sizeText);
            speedText = appJoinText(frame, appFormatSize(frame, manager->bytesPerSecond), Str32Lit("/s"));
            stateName = manager->isCanceling ? Str32Lit("canceling") : Str32Lit("running");
        }
        appDrawCell(ui, font, 3, sizeText, TextAlign_Right, XFERUI_PROGRESS_WIDTH, APP_BUTTON_HEIGHT);
        appDrawCell(ui, font, 4, speedText, TextAlign_Right, APP_SIZE_WIDTH, APP_BUTTON_HEIGHT);
        appDrawCell(ui, font, 5, stateName, TextAlign_Left, XFERUI_STATE_WIDTH, APP_BUTTON_HEIGHT);
        if (uiButton(ui, Str32Lit("Cancel"), XFERUI_CANCEL_WIDTH))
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

static void xferuiDrawFinishedRows(TransferUi* transferUi, UiContext* ui, UiList list)
{
    Str32 stateName = transferUi->tab == TransferTab_Done ? Str32Lit("done") : Str32Lit("failed");
    for (u32 i = list.first; i < list.end; i += 1)
    {
        uiPushIndex(ui, i);
        TransferRecord* record = &transferUi->finishedRecords[i];
        uiBeginRow(ui);
        xferuiDrawPathCells(transferUi, ui, record, APP_SIZE_WIDTH + XFERUI_STATE_WIDTH + 2.0f * UI_SPACING);
        appDrawCell(ui, transferUi->font, 3, appFormatSize(transferUi->frame, record->size), TextAlign_Right, APP_SIZE_WIDTH, APP_BUTTON_HEIGHT);
        appDrawCell(ui, transferUi->font, 4, stateName, TextAlign_Left, XFERUI_STATE_WIDTH, APP_BUTTON_HEIGHT);
        uiEndRow(ui);
        uiPopId(ui);
    }
}

static void xferuiDrawTransfers(TransferUi* transferUi, UiContext* ui)
{
    uiBeginModal(ui, Str32Lit("Transfers"), 860.0f, 480.0f);
    const Str32 tabNames[TransferTab_Count] =
    {
        [TransferTab_Pending] = Str32Lit("Pending"),
        [TransferTab_Done] = Str32Lit("Done"),
        [TransferTab_Failed] = Str32Lit("Failed"),
    };
    uiTabs(ui, tabNames, ArrayCount(tabNames), &transferUi->tab);
    u32 rowCount = transferUi->manager.usedSlotCount;
    if (transferUi->tab != TransferTab_Pending)
    {
        xferuiLoadFinished(transferUi);
        rowCount = transferUi->finishedCount;
    }

    // NOTE: Inside the padding the body scroll has no height limit to measure: take the panel's.
    f32 footerHeight = APP_BUTTON_HEIGHT + UI_SPACING;
    f32 listHeight = fMax(uiGetRemainingLayoutHeight(ui) - 2.0f * 12.0f - footerHeight, APP_BUTTON_HEIGHT);
    uiBeginScroll(ui, Str32Lit("Transfers body"), &transferUi->transfersBodyScroll, 0, 0, 12.0f);
    uiBeginScroll(ui, Str32Lit("Transfer list"), &transferUi->transferListScroll[transferUi->tab], 0, listHeight, 0.0f);
    if (!rowCount)
    {
        appDrawMessage(ui, transferUi->font, Str32Lit("No transfers."), APP_TEXT_COLOR);
    }
    UiList list = uiBeginList(ui, rowCount, APP_BUTTON_HEIGHT);
    if (transferUi->tab == TransferTab_Pending)
    {
        xferuiDrawPendingRows(transferUi, ui, list);
    }
    else
    {
        xferuiDrawFinishedRows(transferUi, ui, list);
    }
    uiEndList(ui, list);
    uiEndScroll(ui);
    uiBeginRow(ui);
    if (transferUi->tab == TransferTab_Pending)
    {
        if (uiButton(ui, Str32Lit("Cancel all"), 90.0f))
        {
            xferCancelAll(&transferUi->manager, &transferUi->db, transferUi->frame);
        }
    }
    else if (uiButton(ui, Str32Lit("Clear"), 72.0f))
    {
        if (transferUi->tab == TransferTab_Done)
        {
            tdbClearDone(&transferUi->db);
        }
        else
        {
            tdbClearFailed(&transferUi->db);
        }
        // NOTE: Read again even if the file is back at its old size by the next update.
        transferUi->finishedTab = TransferTab_Pending;
    }
    if (uiButton(ui, Str32Lit("Close"), 72.0f))
    {
        transferUi->areTransfersShown = 0;
    }
    uiEndRow(ui);
    uiEndScroll(ui);
    uiEndModal(ui);
}

b32 xferuiIsWindowOpen(const TransferUi* transferUi)
{
    return transferUi->isOverwritePromptShown || transferUi->areTransfersShown;
}

void xferuiDrawWindow(TransferUi* transferUi, UiContext* ui)
{
    if (transferUi->isOverwritePromptShown)
    {
        xferuiDrawOverwritePrompt(transferUi, ui);
    }
    else
    {
        xferuiDrawTransfers(transferUi, ui);
    }
}

#undef MM_SCOPE_NAME
