#include "RemoteFileSource.h"
#include "Platform.h"
#include "Strings.h"

#include <string.h>

#define REMOTE_FIXTURE_MODIFIED_TIME 1765000000

typedef struct RemoteFakeDir
{
    Str32 path;
    u32 generatedFileCount; // NOTE: Files named file1.txt, file2.txt, ...
} RemoteFakeDir;

// NOTE: "<dirPath>/file<number>.txt". Size 0 when the stack is full.
static Str32 remotePushGeneratedFileKey(MemoryStack* stack, Str32 dirPath, u32 number)
{
    u32 numberDigits[10];
    u32 numberLength = 0;
    do
    {
        numberDigits[numberLength] = '0' + number % 10;
        numberLength += 1;
        number /= 10;
    } while (number);
    Str32 namePrefix = Str32Lit("/file");
    Str32 nameSuffix = Str32Lit(".txt");
    uptr keyLength = dirPath.size + namePrefix.size + numberLength + nameSuffix.size;
    Str32 key = {0};
    key.data = mmStackPushAligned(stack, keyLength * sizeof(u32), _Alignof(u32));
    if (!key.data)
    {
        return key;
    }
    memcpy(key.data, dirPath.data, dirPath.size * sizeof(u32));
    key.size = dirPath.size;
    memcpy(key.data + key.size, namePrefix.data, namePrefix.size * sizeof(u32));
    key.size += namePrefix.size;
    for (u32 i = 0; i < numberLength; i += 1)
    {
        key.data[key.size] = numberDigits[numberLength - 1 - i];
        key.size += 1;
    }
    memcpy(key.data + key.size, nameSuffix.data, nameSuffix.size * sizeof(u32));
    key.size += nameSuffix.size;
    return key;
}

// NOTE: The fake tree's listing of dirPath, on the source's stack. Returns 0 when the stack is full.
static b32 remoteBuildFakeListing(RemoteFileSource* remote, RemoteListing* listing)
{
    // NOTE: Locals: Str32Lit is a compound literal, not a constant a static table could hold.
    RemoteFakeDir fakeDirs[] =
    {
        {.path = Str32Lit("fake-bucket")},
        {.path = Str32Lit("fake-bucket/huge"), .generatedFileCount = 10050},
        {.path = Str32Lit("fake-bucket/many"), .generatedFileCount = 300},
        {.path = Str32Lit("fake-bucket/sub")},
        {.path = Str32Lit("fake-bucket/sub/deep")},
    };

    // NOTE: Sizes, times and letter case differ, so each sort order shows.
    RemoteFile fakeFiles[] =
    {
        {.key = Str32Lit("fake-bucket/a&b.txt"), .size = 5, .modifiedTime = REMOTE_FIXTURE_MODIFIED_TIME},
        {.key = Str32Lit("fake-bucket/B.txt"), .size = 2000, .modifiedTime = 1764900000},
        {.key = Str32Lit("fake-bucket/empty.txt"), .size = 0, .modifiedTime = 1765100000},
        {.key = Str32Lit("fake-bucket/sub/café.bin"), .size = 40, .modifiedTime = REMOTE_FIXTURE_MODIFIED_TIME},
        {.key = Str32Lit("fake-bucket/sub/deep/x.txt"), .size = 7, .modifiedTime = REMOTE_FIXTURE_MODIFIED_TIME},
    };

    MemoryStack* stack = &remote->stack;
    u32 childDirCount = 0;
    u32 generatedFileCount = 0;
    for (u32 i = 0; i < ArrayCount(fakeDirs); i += 1)
    {
        if (str32Equals(str32GetParentPath(fakeDirs[i].path), remote->dirPath))
        {
            childDirCount += 1;
        }
        if (str32Equals(fakeDirs[i].path, remote->dirPath))
        {
            generatedFileCount = fakeDirs[i].generatedFileCount;
        }
    }
    u32 fileCount = generatedFileCount;
    for (u32 i = 0; i < ArrayCount(fakeFiles); i += 1)
    {
        if (str32Equals(str32GetParentPath(fakeFiles[i].key), remote->dirPath))
        {
            fileCount += 1;
        }
    }

    listing->childDirNames = mmStackPushAligned(stack, childDirCount * sizeof(Str32), _Alignof(Str32));
    listing->files = mmStackPushAligned(stack, fileCount * sizeof(RemoteFile), _Alignof(RemoteFile));
    if ((childDirCount && !listing->childDirNames) || (fileCount && !listing->files))
    {
        return 0;
    }
    for (u32 i = 0; i < ArrayCount(fakeDirs); i += 1)
    {
        if (str32Equals(str32GetParentPath(fakeDirs[i].path), remote->dirPath))
        {
            listing->childDirNames[listing->childDirCount] = fakeDirs[i].path;
            listing->childDirCount += 1;
        }
    }
    for (u32 i = 0; i < ArrayCount(fakeFiles); i += 1)
    {
        if (str32Equals(str32GetParentPath(fakeFiles[i].key), remote->dirPath))
        {
            listing->files[listing->fileCount] = fakeFiles[i];
            listing->fileCount += 1;
        }
    }
    for (u32 i = 0; i < generatedFileCount; i += 1)
    {
        RemoteFile* file = &listing->files[listing->fileCount];
        file->key = remotePushGeneratedFileKey(stack, remote->dirPath, i + 1);
        if (!file->key.size)
        {
            return 0;
        }
        file->size = 3 + (uptr)(i * 7919 % 100000);
        file->modifiedTime = REMOTE_FIXTURE_MODIFIED_TIME - (i64)(i * 7577 % 1000000);
        listing->fileCount += 1;
    }
    return 1;
}

void remoteCreate(RemoteFileSource* remote, MemoryStack stack)
{
    RemoteFileSource emptyRemote = {0};
    *remote = emptyRemote;
    remote->stack = stack;
}

void remoteStartListDir(RemoteFileSource* remote, Str32 dirPath)
{
    MemoryStackMark stackStart = {0};
    mmStackRewind(&remote->stack, stackStart);
    Str32 dirPathCopy = {0};
    if (dirPath.size && dirPath.size <= remote->stack.size / sizeof(u32))
    {
        dirPathCopy.data = mmStackPushAligned(&remote->stack, dirPath.size * sizeof(u32), _Alignof(u32));
    }
    remote->hasFailed = dirPath.size && !dirPathCopy.data;
    if (dirPathCopy.data)
    {
        // NOTE: The path can be a slice of the previous result on this stack.
        memmove(dirPathCopy.data, dirPath.data, dirPath.size * sizeof(u32));
        dirPathCopy.size = dirPath.size;
    }
    remote->dirPath = dirPathCopy;
    remote->listingReadySeconds = sysGetSeconds() + REMOTE_FAKE_DELAY_SECONDS;
    remote->isListing = 1;
}

void remoteCancelListDir(RemoteFileSource* remote)
{
    remote->isListing = 0;
}

RemoteListDirResult remotePollListDir(RemoteFileSource* remote)
{
    RemoteListDirResult result = {0};
    if (!remote->isListing || sysGetSeconds() < remote->listingReadySeconds)
    {
        return result;
    }
    remote->isListing = 0;
    result.isFinished = 1;
    result.hasFailed = remote->hasFailed || !remoteBuildFakeListing(remote, &result.listing);
    if (result.hasFailed)
    {
        RemoteListing emptyListing = {0};
        result.listing = emptyListing;
    }
    return result;
}
