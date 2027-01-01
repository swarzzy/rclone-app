#pragma once

// Remote file source: everything the app does with S3. This is its only view of the backend, and nothing here is about
// rclone: another backend, such as the bare S3 API, replaces RemoteFileSource.c and no other app code changes. Every
// slow call is started, then polled on the main thread.
//
// Browsing, on a RemoteFileSource. One listing runs at a time:
//
//     remoteCreate(&remote, listingStack, &frameStack);
//     remoteSetConnection(&remote, &connection);           // copied; stops a running listing
//     remoteStartListDir(&remote, Str32Lit("bucket/sub"));  // stops a listing still running
//     RemoteListDirResult result = remotePollListDir(&remote);
//     if (result.isFinished && !result.error.size) { use result.listing; }
//
// A path starts with the bucket; the empty path lists the buckets. Listings hide ".dir", the zero-byte object
// that keeps an empty folder. A new start or a cancel stops the running listing, and its result never comes.
//
// Transfers, on any connection. A job is a plain struct of the caller's, polled until it finished, at least every 30
// seconds:
//
//     RemoteCopyJob job = {0};
//     remoteStartUpload(scratch, &connection, localPath, remotePath, RemoteExisting_Fail, &job);
//     remotePollCopy(scratch, &job);                        // every update, while !job.isFinished
//
//     RemoteFileLookupJob job = {0};
//     remoteStartFileLookup(scratch, &connection, remotePath, &job);
//     remotePollFileLookup(scratch, &job);                  // every update, while !job.isFinished; then use job.version
//
//     RemoteTreeJob job = {0};
//     remoteStartCompareTree(scratch, &connection, localPath, remotePath, &job);
//     remotePollTree(scratch, &job);                        // every update, while !job.isFinished; then use job.files
//
//     RemoteDeleteJob job = {0};
//     remoteStartDeleteFile(scratch, &connection, remotePath, &job);
//     remotePollDelete(scratch, &job);                      // every update, while !job.isFinished
//
// Local paths are absolute. A file has the same name on disk and in S3. S3 allows names Windows doesn't: don't start a
// download or make a folder with one (xferIsDownloadAllowed).

#include "Base.h"
#include "Memory.h"

// NOTE: Empty keys list anonymously.
typedef struct RemoteConnection
{
    Str32 endpoint;
    Str32 region;
    Str32 accessKeyId;
    Str32 secret;
} RemoteConnection;

typedef struct RemoteFile
{
    Str32 key; // NOTE: Full path, starting with the directory's path.
    uptr size; // NOTE: Bytes.
    i64 modifiedTimeSeconds; // NOTE: Unix time, seconds.
} RemoteFile;

typedef struct RemoteListing
{
    Str32* childDirNames; // NOTE: Full paths of the subdirectories.
    u32 childDirCount;
    RemoteFile* files;
    u32 fileCount;
    b32 hasDirMarker; // NOTE: The directory holds its hidden ".dir".
} RemoteListing;

typedef struct RemoteFileSource
{
    MemoryStack stack;
    MemoryStack* scratch;
    MemoryStackMark connectionStart;
    MemoryStackMark listingStart; // NOTE: After the connection; each start reuses the space from here.
    RemoteConnection connection; // NOTE: On the stack.
    i64 jobId;
    b32 isListing;
    Str32 startError; // NOTE: A start that failed at once: the first poll reports it.
} RemoteFileSource;

typedef struct RemoteListDirResult
{
    b32 isFinished; // NOTE: 1 once, on the poll that finishes the listing.
    Str32 error; // NOTE: When it failed: the backend's error text. The listing is empty.
    RemoteListing listing; // NOTE: Valid until the next remoteStartListDir.
} RemoteListDirResult;

// The caller supplies a dedicated stack for the listings and a scratch stack that outlives the source.
void remoteCreate(RemoteFileSource* remote, MemoryStack stack, MemoryStack* scratch);
void remoteSetConnection(RemoteFileSource* remote, const RemoteConnection* connection);
// "bucket/", "/bucket" or "bucket//a": a folder without a name. Every listing that has one fails.
b32 remoteHasEmptyPathPart(Str32 path);
// Copies dirPath, which can point into the previous listing.
void remoteStartListDir(RemoteFileSource* remote, Str32 dirPath);
void remoteCancelListDir(RemoteFileSource* remote);
RemoteListDirResult remotePollListDir(RemoteFileSource* remote);

// What a copy does when its target exists already.
typedef enum RemoteExisting
{
    RemoteExisting_Overwrite, // NOTE: Always sends it, also when both look the same.
    RemoteExisting_Skip, // NOTE: Keeps it and succeeds.
    RemoteExisting_Fail, // NOTE: Only when its size or modified time differs.
    RemoteExisting_Count
} RemoteExisting;

// One file on its way. Zeroed is not started.
typedef struct RemoteCopyJob
{
    i64 id; // NOTE: The backend's. 0 when the start failed.
    b32 isFinished;
    Str32 error; // NOTE: When it failed: the backend's error text, on scratch.second.
    uptr bytesDone; // NOTE: So far, while it runs. Can pass the file's size when the backend tried again.
    uptr bytesPerSecond;
} RemoteCopyJob;

// Copy "bucket/path" to localPath, making missing folders, or localPath to "bucket/path". A start that fails finishes the
// job. scratch.first is rewound.
void remoteStartDownload(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, Str32 localPath,
    RemoteExisting existing, RemoteCopyJob* job);
void remoteStartUpload(Scratch scratch, const RemoteConnection* connection, Str32 localPath, Str32 remotePath,
    RemoteExisting existing, RemoteCopyJob* job);
void remotePollCopy(Scratch scratch, RemoteCopyJob* job);
// Asks a running copy, file lookup or delete to stop and returns at once. It then finishes with an error, or without
// one if it was done already: keep polling a copy or a delete.
void remoteStopJob(MemoryStack* scratch, i64 jobId);

// What S3 holds at a path. The same version later means nobody wrote the file in between. Zeroed is no file.
typedef struct RemoteVersion
{
    uptr size; // NOTE: Bytes.
    i64 uploadTimeSeconds; // NOTE: Unix time, seconds. 0 when there is no file.
} RemoteVersion;

// One file being looked up. Zeroed is not started.
typedef struct RemoteFileLookupJob
{
    i64 id; // NOTE: The backend's. 0 when the start failed.
    b32 isFinished;
    Str32 error; // NOTE: When it failed: the backend's error text, on scratch.second. A missing file isn't an error.
    RemoteVersion version;
    i64 modifiedTime100ns; // NOTE: Unix time in 100 ns, of the local file it was uploaded from. 0 when S3 doesn't have it:
                      // another program uploaded the file.
} RemoteFileLookupJob;

// Looks up the file at "bucket/path". scratch.first is rewound.
void remoteStartFileLookup(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, RemoteFileLookupJob* job);
void remotePollFileLookup(Scratch scratch, RemoteFileLookupJob* job);

// One file or folder being deleted. Zeroed is not started.
typedef struct RemoteDeleteJob
{
    i64 id; // NOTE: The backend's. 0 when the start failed.
    b32 isFinished;
    Str32 error; // NOTE: When it failed: the backend's error text, on scratch.second. Nothing there isn't an error.
} RemoteDeleteJob;

// Delete the file at "bucket/path", or everything below the folder at "bucket/path", its ".dir" included. A versioned
// bucket keeps the old versions. A folder that fails or is stopped can be partly deleted.
// A folder without a name (a path that ends in "/") is refused. scratch.first is rewound.
void remoteStartDeleteFile(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, RemoteDeleteJob* job);
void remoteStartDeleteFolder(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, RemoteDeleteJob* job);
void remotePollDelete(Scratch scratch, RemoteDeleteJob* job);

// A file or folder at any depth below the one that was read.
typedef struct RemoteTreeFile
{
    Str32 path; // NOTE: From that folder: "a/b.txt".
    b32 isDir;
    uptr size; // NOTE: Bytes; 0 for a folder.
    i64 modifiedTime100ns; // NOTE: Comparisons: the local file's, Unix time in 100 ns.
    b32 isInS3; // NOTE: Comparisons: S3 has a file at path, the same or not. 0 for a folder.
    b32 needsDirMarker; // NOTE: Comparisons: a folder with nothing in it, here or in S3: only a ".dir" can keep it there.
} RemoteTreeFile;

// A whole folder being read. Zeroed is not started. Keep it unchanged between polls.
typedef struct RemoteTreeJob
{
    i64 id; // NOTE: The backend's. 0 when nothing runs.
    b32 isFinished;
    Str32 error; // NOTE: When it failed: the backend's error text, on scratch.second. There are no files then.
    RemoteTreeFile* files; // NOTE: Once finished, on scratch.second: folders first, comparisons by path. ".dir" is hidden.
    u32 fileCount;
    b32 needsDirMarker; // NOTE: Comparisons: the same for the folder itself.
    Str32 localPath; // NOTE: Comparisons. The caller's text, like remotePath: valid until the job finished.
    Str32 remotePath;
    i64 remoteListId; // NOTE: Comparisons: the backend's finished listing of the folder in S3.
} RemoteTreeJob;

// Reads everything below "bucket/path".
void remoteStartListTree(Scratch scratch, const RemoteConnection* connection, Str32 remotePath, RemoteTreeJob* job);
// Reads everything below the local folder, and which of it "bucket/path" has: by name only.
// remoteStartFileLookup tells about the version there.
void remoteStartCompareTree(Scratch scratch, const RemoteConnection* connection, Str32 localPath, Str32 remotePath, RemoteTreeJob* job);
void remotePollTree(Scratch scratch, RemoteTreeJob* job);
// No result comes after it.
void remoteCancelTree(MemoryStack* scratch, RemoteTreeJob* job);

// Makes the folder path, "a/b", below the local folder root, and every missing one above it. Logs why and returns
// 0 when it can't.
b32 remoteMakeLocalFolder(MemoryStack* scratch, Str32 root, Str32 path);
