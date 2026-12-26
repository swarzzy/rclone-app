#pragma once

// Transfer manager: a circular buffer of slots. Pending transfers from TransferDb enter at its end. The first one runs
// as an rclone copy job, and once finished it leaves for TransferDb's done or failed file. Errors go to the log.
//
//     tdbAppendPending(&db, scratch, TransferDirection_Download, remoteName, remotePath, localPath, size);
//     TransferUpdateResult result = xferUpdate(&manager, &db, scratches, remotes, remoteCount, sysGetSeconds());
//     for (u32 i = 0; i < manager.usedSlotCount; i += 1)   // 0 is running
//     {
//         TransferRecord* slot = &manager.slots[(manager.firstSlot + i) % XFER_SLOT_COUNT];
//     }

#include "RemoteFileSource.h"
#include "TransferDb.h"

#define XFER_SLOT_COUNT 128
#define XFER_POLL_INTERVAL 0.2 // NOTE: Seconds. rclone forgets a finished job after a minute.

typedef struct TransferManager
{
    TransferRecord slots[XFER_SLOT_COUNT];
    u32 firstSlot; // NOTE: The oldest transfer: the running one.
    u32 usedSlotCount;
    i64 jobId; // NOTE: The first slot's rclone job. 0 before it starts.
    f64 lastPollTime; // NOTE: Seconds.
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

// now is from sysGetSeconds. A transfer whose remote isn't in remotes fails.
TransferUpdateResult xferUpdate(TransferManager* manager, TransferDb* db, Scratch scratch, const TransferRemote* remotes, u32 remoteCount, f64 now);
