#pragma once

// Everything the app does with transfers: queues the files the user picks, runs the transfer manager, and draws the
// bottom bar, the Transfers window and the overwrite prompt.
//
//     TransferUi* transferUi = xferuiCreate(...);                    // once
//     TransferUpdateResult result = xferuiUpdate(...);     // every update, before the UI
//     b32 wasWindowOpen = xferuiIsWindowOpen(transferUi);            // then begin a modal frame
//     xferuiDrawBar(transferUi, ui);
//     if (wasWindowOpen) xferuiDrawWindow(transferUi, ui);
//     xferuiStartUploads(transferUi, &fileIndex, remoteName);                    // after uiEnd: opens a native dialog

#include "FileIndex.h"
#include "Memory.h"
#include "ScriptRunner.h"
#include "TransferManager.h"
#include "Ui.h"

typedef struct TransferUi TransferUi;

// Lives on permanent and keeps every pointer. Both scratch stacks are rewound by the app after every update. Picked files stay on
// permanent until the overwrite prompt is answered, then it is rewound: nothing else may push there meanwhile. Under a
// script the transfer files get test names. 0 when permanent is full.
TransferUi* xferuiCreate(MemoryStack* permanent, Scratch scratch, ScriptRunner* runner, b32 isScript,
    TextFont* font, Str8 exeDirectory);
TransferUpdateResult xferuiUpdate(TransferUi* transferUi, const TransferRemote* remotes, u32 remoteCount, f64 now);
void xferuiDrawBar(TransferUi* transferUi, UiContext* ui);
// The Transfers window or the overwrite prompt, both modal.
b32 xferuiIsWindowOpen(const TransferUi* transferUi);
void xferuiDrawWindow(TransferUi* transferUi, UiContext* ui);
// Queue the files selected in index, or files picked for its open folder, on the remote with that name. Each asks where or what with a native dialog.
void xferuiStartDownloads(TransferUi* transferUi, FileIndex* index, Str32 remoteName);
void xferuiStartUploads(TransferUi* transferUi, FileIndex* index, Str32 remoteName);
