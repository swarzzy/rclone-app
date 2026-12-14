#include "RemoteFileSource.h"
#include "Strings.h"
#include "Utf8.h"
#include "S3Fixture.c"

#include <float.h>
#include <windows.h>

#define REMOTE_STACK_SIZE Megabytes(64)

typedef struct RemoteConfig
{
    wchar_t path[MAX_PATH * 4]; // NOTE: Root with a trailing separator, then room for the search pattern.
    uptr rootLength;
    f64 delaySeconds;
} RemoteConfig;

// NOTE: Both the config and relative roots are resolved from the exe, independent of the working directory.
static RemoteConfig* remoteReadConfig(RemoteFileSource* remote)
{
    RemoteConfig* config = mmStackPush(&remote->stack, sizeof(*config));
    if (!config)
    {
        return 0;
    }
    wchar_t* path = config->path;
    DWORD length = GetModuleFileNameW(0, path, ArrayCount(config->path));
    if (!length || length == ArrayCount(config->path))
    {
        return 0;
    }
    wchar_t* fileName = wcsrchr(path, L'\\') + 1;
    if (swprintf(fileName, ArrayCount(config->path) - (fileName - path), L"%hs", remote->configFileName) < 0)
    {
        return 0;
    }
    FILE* file = _wfopen(path, L"rb");
    if (!file)
    {
        return 0;
    }

    char root[4096] = {0};
    char delay[64] = {0};
    b32 hasRoot = fgets(root, sizeof(root), file) != 0;
    b32 hasDelay = fgets(delay, sizeof(delay), file) != 0;
    b32 hasError = fgetc(file) != EOF || ferror(file);
    fclose(file);
    root[strcspn(root, "\r\n")] = 0;
    if (!hasRoot || !root[0] || hasError)
    {
        return 0;
    }
    b32 isAbsolute = root[0] == '/' || root[0] == '\\' || root[1] == ':';
    wchar_t* rootStart = isAbsolute ? path : fileName;
    int capacity = (int)(ArrayCount(config->path) - (rootStart - path));
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, root, -1, rootStart, capacity))
    {
        return 0;
    }
    uptr rootLength = wcslen(path);
    if (rootLength + 1 + MAX_PATH > ArrayCount(config->path))
    {
        return 0;
    }
    if (path[rootLength - 1] != L'\\' && path[rootLength - 1] != L'/')
    {
        path[rootLength++] = L'\\';
    }
    config->rootLength = rootLength;
    config->delaySeconds = REMOTE_FAKE_DELAY_SECONDS;
    if (hasDelay)
    {
        delay[strcspn(delay, "\r\n")] = 0;
        char* end = 0;
        f64 seconds = strtod(delay, &end);
        if (end == delay || *end || !(seconds >= 0.0 && seconds <= DBL_MAX))
        {
            return 0;
        }
        config->delaySeconds = seconds;
    }
    return config;
}

// NOTE: Both arrays start at one entry and double when full. The next start reclaims the old arrays too.
static void* remoteGrowArray(MemoryStack* stack, void* entries, u32 count, uptr entrySize)
{
    if (count && (count & (count - 1)))
    {
        return entries;
    }
    void* grown = mmStackPush(stack, (count ? count * 2 : 1) * entrySize);
    if (grown && count)
    {
        memcpy(grown, entries, count * entrySize);
    }
    return grown;
}

static b32 remoteAddEntry(MemoryStack* stack, RemoteListing* listing, Str32 key, b32 isDir, uptr size, i64 modifiedTime)
{
    if (isDir)
    {
        listing->childDirNames = remoteGrowArray(stack, listing->childDirNames, listing->childDirCount, sizeof(Str32));
        if (!listing->childDirNames)
        {
            return 0;
        }
        listing->childDirNames[listing->childDirCount++] = key;
    }
    else
    {
        listing->files = remoteGrowArray(stack, listing->files, listing->fileCount, sizeof(RemoteFile));
        if (!listing->files)
        {
            return 0;
        }
        RemoteFile* file = &listing->files[listing->fileCount++];
        file->key = key;
        file->size = size;
        file->modifiedTime = modifiedTime;
    }
    return 1;
}

static b32 remoteListFixture(RemoteFileSource* remote, RemoteListing* listing, FILE* fixture)
{
    MemoryStack* stack = &remote->stack;
    Str32 dirPath = remote->dirPath;
    S3FixtureObject object = {0};
    const char* error = 0;
    while (s3ReadObject(fixture, &object, &error))
    {
        MemoryStackMark mark = mmStackGetMark(stack);
        Str32 key = utf8ToStr32(stack, object.path);
        if (!key.size)
        {
            return 0;
        }
        if (dirPath.size && (!str32StartsWith(key, dirPath) || key.size == dirPath.size || key.data[dirPath.size] != '/'))
        {
            mmStackRewind(stack, mark);
            continue;
        }

        // NOTE: Deeper objects contribute only their first directory below dirPath, once.
        uptr childEnd = dirPath.size ? dirPath.size + 1 : 0;
        while (childEnd < key.size && key.data[childEnd] != '/')
        {
            childEnd += 1;
        }
        b32 isDir = childEnd < key.size;
        if (isDir)
        {
            key.size = childEnd;
            u32 i = 0;
            while (i < listing->childDirCount && !str32Equals(listing->childDirNames[i], key))
            {
                i += 1;
            }
            if (i < listing->childDirCount)
            {
                mmStackRewind(stack, mark);
                continue;
            }
        }
        if (!remoteAddEntry(stack, listing, key, isDir, object.size, 1765000000))
        {
            return 0;
        }
    }
    return !error;
}

static b32 remoteListDisk(RemoteFileSource* remote, RemoteListing* listing)
{
    MemoryStack* stack = &remote->stack;
    RemoteConfig* config = remote->config;
    wchar_t* pattern = config->path + config->rootLength;
    Str8 prefix = {0};
    if (remote->dirPath.size)
    {
        // NOTE: A remote path is a sequence of names below the configured root.
        uptr nameStart = 0;
        for (uptr i = 0; i <= remote->dirPath.size; i += 1)
        {
            u32 character = i == remote->dirPath.size ? '/' : remote->dirPath.data[i];
            if (character == '/')
            {
                Str32 part =
                {
                    .data = remote->dirPath.data + nameStart,
                    .size = i - nameStart,
                };
                if (!part.size || str32Equals(part, Str32Lit(".")) || str32Equals(part, Str32Lit("..")))
                {
                    return 0;
                }
                nameStart = i + 1;
            }
            else if (!character || character == '\\' || character == ':')
            {
                return 0;
            }
        }
        Str8 dirPath = utf8FromStr32(stack, remote->dirPath);
        prefix = str8Concat(stack, dirPath, Str8Lit("/"));
        if (!dirPath.size || !prefix.size)
        {
            return 0;
        }
        int capacity = (int)(ArrayCount(config->path) - config->rootLength - 2);
        int length = MultiByteToWideChar(CP_UTF8, 0, (char*)prefix.data, (int)prefix.size, pattern, capacity);
        if (!length)
        {
            return 0;
        }
        pattern += length;
    }
    wcscpy(pattern, L"*");
    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(config->path, &entry);
    if (search == INVALID_HANDLE_VALUE)
    {
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    b32 ok = 1;
    do
    {
        if (!wcscmp(entry.cFileName, L".") || !wcscmp(entry.cFileName, L".."))
        {
            continue;
        }
        u8 nameBytes[MAX_PATH * UTF8_MAX_BYTES];
        int length = WideCharToMultiByte(CP_UTF8, 0, entry.cFileName, -1, (char*)nameBytes, sizeof(nameBytes), 0, 0);
        if (!length)
        {
            ok = 0;
            break;
        }
        Str8 name =
        {
            .data = nameBytes,
            .size = (uptr)length - 1,
        };
        Str8 pathBytes = str8Concat(stack, prefix, name);
        Str32 key = utf8ToStr32(stack, pathBytes);
        b32 isDir = entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        uptr size = ((u64)entry.nFileSizeHigh << 32) | entry.nFileSizeLow;
        FILETIME time = entry.ftLastWriteTime;
        // NOTE: Windows counts 100 ns ticks since 1601. Unix seconds start in 1970.
        u64 ticks = ((u64)time.dwHighDateTime << 32) | time.dwLowDateTime;
        i64 modifiedTime = (i64)(ticks / 10000000) - 11644473600LL;
        if (!key.size || !remoteAddEntry(stack, listing, key, isDir, size, modifiedTime))
        {
            ok = 0;
            break;
        }
    } while (FindNextFileW(search, &entry));
    ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(search);
    return ok;
}

static b32 remoteBuildListing(RemoteFileSource* remote, RemoteListing* listing)
{
    RemoteConfig* config = remote->config;
    wchar_t* fileName = config->path + config->rootLength;
    wcscpy(fileName, L"*.virtual_dir");
    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(config->path, &entry);
    if (search != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                FindClose(search);
                wcscpy(fileName, entry.cFileName);
                FILE* fixture = _wfopen(config->path, L"rb");
                if (!fixture)
                {
                    return 0;
                }
                b32 ok = remoteListFixture(remote, listing, fixture);
                fclose(fixture);
                return ok;
            }
        } while (FindNextFileW(search, &entry));
        b32 finished = GetLastError() == ERROR_NO_MORE_FILES;
        FindClose(search);
        if (!finished)
        {
            return 0;
        }
    }
    else if (GetLastError() != ERROR_FILE_NOT_FOUND)
    {
        return 0;
    }
    return remoteListDisk(remote, listing);
}

b32 remoteCreate(RemoteFileSource* remote)
{
    RemoteFileSource emptyRemote = {0};
    *remote = emptyRemote;
    remote->configFileName = "remote.conf";
    remote->stack = mmStackReserve(REMOTE_STACK_SIZE);
    return remote->stack.memory != 0;
}

void remoteStartListDir(RemoteFileSource* remote, Str32 dirPath, f64 nowSeconds)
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
    remote->config = remoteReadConfig(remote);
    remote->hasFailed = remote->hasFailed || !remote->config;
    remote->listingReadySeconds = nowSeconds + (remote->config ? remote->config->delaySeconds : REMOTE_FAKE_DELAY_SECONDS);
    remote->isListing = 1;
}

void remoteCancelListDir(RemoteFileSource* remote)
{
    remote->isListing = 0;
}

RemoteListDirResult remotePollListDir(RemoteFileSource* remote, f64 nowSeconds)
{
    RemoteListDirResult result = {0};
    if (!remote->isListing || nowSeconds < remote->listingReadySeconds)
    {
        return result;
    }
    remote->isListing = 0;
    result.isFinished = 1;
    result.hasFailed = remote->hasFailed || !remoteBuildListing(remote, &result.listing);
    if (result.hasFailed)
    {
        RemoteListing emptyListing = {0};
        result.listing = emptyListing;
    }
    return result;
}
