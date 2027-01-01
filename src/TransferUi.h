#pragma once

// Everything the app does with transfers: queues the files and folders the user picks, runs the transfer manager, and
// draws the bottom bar, the Transfers window, the overwrite prompt and the "Reading folder" and "Checking files" windows.
//
//     TransferUi* transferUi = xferuiCreate(...);              // once
//     TransferUpdateResult result = xferuiUpdate(...);       // every update, before the UI
//     b32 wasWindowOpen = xferuiIsWindowOpen(transferUi);      // then begin a modal frame
//     xferuiDrawBar(transferUi, ui);
//     if (wasWindowOpen) xferuiDrawWindow(transferUi, ui);
//     xferuiStartUploads(transferUi, &fileIndex, remoteName);  // after uiEnd: opens a native dialog

#include "FileIndex.h"
#include "FolderTransfer.h"
#include "Memory.h"
#include "ScriptRunner.h"
#include "TransferManager.h"
#include "Ui.h"

typedef struct TransferUi TransferUi;

// Lives on permanent and keeps every pointer. Both scratch stacks are rewound by the app after every update. Picked files
// stay on batchStack until the overwrite prompt is answered and picked folders are read, then it is emptied: nothing else
// may use it. Under a script the transfer files get test names. 0 when permanent is full.
TransferUi* xferuiCreate(MemoryStack* permanent, MemoryStack* batchStack, Scratch scratch, ScriptRunner* runner, b32 isScript,
    TextFont* font, Str8 exeDirectory);
TransferUpdateResult xferuiUpdate(TransferUi* transferUi, const TransferRemote* remotes, u32 remoteCount, f64 nowSeconds);
void xferuiDrawBar(TransferUi* transferUi, UiContext* ui);
// The Transfers window, the overwrite prompt, or the "Reading folder" or "Checking files" window, all modal.
b32 xferuiIsWindowOpen(const TransferUi* transferUi);
void xferuiDrawWindow(TransferUi* transferUi, UiContext* ui);
// Queue the files and folders selected in index, or files or one folder picked for its open folder, on the remote with
// that name. Each asks where or what with a native dialog.
void xferuiStartDownloads(TransferUi* transferUi, FileIndex* index, Str32 remoteName);
void xferuiStartUploads(TransferUi* transferUi, FileIndex* index, Str32 remoteName);
void xferuiStartFolderUpload(TransferUi* transferUi, FileIndex* index, Str32 remoteName);
// The same without a dialog, for files and folders in any mix.
void xferuiStartDroppedUploads(TransferUi* transferUi, FileIndex* index, Str32 remoteName, const Str8* paths, u32 pathCount);
// Writes the zero-byte file that is uploaded as a folder's ".dir". Returns its path, on scratch.first; empty when it can't.
Str32 xferuiMakeDirMarkerFile(TransferUi* transferUi);
