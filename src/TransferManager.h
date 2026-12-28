#pragma once

// Transfer manager: a circular buffer of slots. Pending transfers from TransferDb enter at its end. The first one runs
// as a copy job of RemoteFileSource.h, and once finished it leaves for TransferDb's done or failed file. Errors go to
// the log.
// An upload first looks its target up: it runs only when S3 still holds what the user chose to replace (replacedVersion),
// or nothing. A target that is the local file already counts as done, any other fails the upload. So does a local file
// that isn't the one the user chose any more (size, localModifiedTime). Skip uploads aren't checked.
//
//     tdbAppendPending(&db, scratch, TransferDirection_Download, RemoteExisting_Overwrite, noVersion, remoteName, remotePath,
//         localPath, size, 0);
//     TransferUpdateResult result = xferUpdate(&manager, &db, scratches, remotes, remoteCount, sysGetSeconds());
//     for (u32 i = 0; i < manager.usedSlotCount; i += 1)   // 0 is running
//     {
//         TransferRecord* slot = &manager.slots[(manager.firstSlot + i) % XFER_SLOT_COUNT];
//     }
//     xferCancel(&manager, &db, scratch, index);
//     xferPause(&manager, scratch);   // until xferResume(&manager)

#include "RemoteFileSource.h"
#include "TransferDb.h"

#define XFER_SLOT_COUNT 128
// NOTE: Every transfer takes at least this long.
#define XFER_POLL_INTERVAL_SECONDS 0.05

typedef struct TransferManager
{
    TransferRecord slots[XFER_SLOT_COUNT];
    u32 firstSlot; // NOTE: The oldest transfer: the running one.
    u32 usedSlotCount;
    i64 jobId; // NOTE: The first slot's copy job, or the check before it. 0 before it starts.
    b32 isChecking; // NOTE: jobId looks up an upload's target.
    f64 lastPollSeconds;
    uptr bytesDone; // NOTE: Of the running one, at most its size.
    uptr bytesPerSecond;
    b32 isCanceling; // NOTE: The running one was told to stop. It keeps its slot until its job finished.
    b32 isPaused; // NOTE: Nothing starts.
    b32 isStoppingForPause; // NOTE: The running one was told to stop. Once it did, it waits as the first one again.
    b32 hasUploadSucceeded; // NOTE: Since the last didUploadsFinish.
} TransferManager;

// A remote a transfer can name.
typedef struct TransferRemote
{
    Str32 name;
    RemoteConnection connection;
} TransferRemote;

typedef struct TransferUpdateResult
{
    b32 isActive; // NOTE: Keep updating.
    b32 didUploadsFinish; // NOTE: Once, when the slots hold no more uploads and at least one succeeded.
} TransferUpdateResult;

// The finished lookup found the local file itself in S3: the same size and modified time. An object without a stored
// modified time (another program uploaded it) never is.
b32 xferIsLocalFileSameAsRemote(SysFileInfo localFile, const RemoteFileLookupJob* remoteLookup);
// Windows allows every name in localPath, an absolute path made from remotePath, and it means no other place than there.
b32 xferIsDownloadAllowed(Str32 remotePath, Str32 localPath);
// 0 when no remote has the name.
const RemoteConnection* xferFindConnection(const TransferRemote* remotes, u32 remoteCount, Str32 name);
// nowSeconds is from sysGetSeconds. A transfer whose remote isn't in remotes fails.
TransferUpdateResult xferUpdate(TransferManager* manager, TransferDb* db, Scratch scratch, const TransferRemote* remotes,
    u32 remoteCount, f64 nowSeconds);
// Canceled transfers are removed: they reach neither done nor failed. A running copy that completes before it could stop
// is done. index counts from the running transfer.
void xferCancel(TransferManager* manager, TransferDb* db, MemoryStack* scratch, u32 index);
// Also the pending ones that have no slot yet.
void xferCancelAll(TransferManager* manager, TransferDb* db, MemoryStack* scratch);
// Stops the running copy, which starts from zero after xferResume. One that completes before it could stop is done.
void xferPause(TransferManager* manager, MemoryStack* scratch);
void xferResume(TransferManager* manager);
