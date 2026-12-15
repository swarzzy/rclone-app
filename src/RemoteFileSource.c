#define MM_SCOPE_NAME "Remote"

// NOTE: windows.h and CRT file calls are a STYLE.md exception for this mock. Both go away with the real remote.
#include "RemoteFileSource.h"
#include "Platform.h"
#include "Strings.h"
#include "Utf8.h"
#include "S3Fixture.c"

#include <float.h>
#include <windows.h>

#define REMOTE_FIXTURE_MODIFIED_TIME 1765000000
#define REMOTE_PATH_CAPACITY (MAX_PATH * 4)
#define REMOTE_DELAY_TEXT_CAPACITY 64
#define FILETIME_TICKS_PER_SECOND 10000000
#define FILETIME_TO_UNIX_OFFSET_SECONDS 11644473600LL

typedef struct RemoteConfig
{
    const char* fileName;
    wchar_t path[REMOTE_PATH_CAPACITY]; // NOTE: Root with a trailing separator, then room for the search pattern.
    uptr rootLength;
} RemoteConfig;

// NOTE: Both the config and relative roots are resolved from the exe, independent of the working directory.
static b32 remoteReadConfig(RemoteConfig* config, f64* delaySeconds)
{
    wchar_t* path = config->path;
    DWORD length = GetModuleFileNameW(0, path, ArrayCount(config->path));
    if (!length || length == ArrayCount(config->path))
    {
        return 0;
    }
    wchar_t* fileName = wcsrchr(path, L'\\') + 1;
    if (swprintf(fileName, ArrayCount(config->path) - (fileName - path), L"%hs", config->fileName) < 0)
    {
        return 0;
    }
    FILE* file = _wfopen(path, L"rb");
    if (!file)
    {
        return 0;
    }

    char root[REMOTE_PATH_CAPACITY * UTF8_MAX_BYTES] = {0};
    char delay[REMOTE_DELAY_TEXT_CAPACITY] = {0};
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
        path[rootLength] = L'\\';
        rootLength += 1;
    }
    config->rootLength = rootLength;
    if (hasDelay)
    {
        delay[strcspn(delay, "\r\n")] = 0;
        char* end = 0;
        f64 seconds = strtod(delay, &end);
        if (end == delay || *end || !(seconds >= 0.0 && seconds <= DBL_MAX))
        {
            return 0;
        }
        *delaySeconds = seconds;
    }
    return 1;
}

// NOTE: Both arrays start at one entry and double when full. The next start reclaims the old arrays too.
static void* remoteGrowArray(MemoryStack* stack, void* entries, u32 count, uptr entrySize)
{
    if (count && (count & (count - 1)))
    {
        return entries;
    }
    uptr capacity = count ? (uptr)count * 2 : 1;
    uptr size = capacity * entrySize;
    if (size > Kilobytes(1))
    {
        mmStackGetMarkNamed(stack, "listing entries");
    }
    void* grownEntries = mmStackPush(stack, size);
    if (grownEntries && count)
    {
        memcpy(grownEntries, entries, count * entrySize);
    }
    return grownEntries;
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
        listing->childDirNames[listing->childDirCount] = key;
        listing->childDirCount += 1;
    }
    else
    {
        listing->files = remoteGrowArray(stack, listing->files, listing->fileCount, sizeof(RemoteFile));
        if (!listing->files)
        {
            return 0;
        }
        RemoteFile* file = &listing->files[listing->fileCount];
        file->key = key;
        file->size = size;
        file->modifiedTime = modifiedTime;
        listing->fileCount += 1;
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
        MemoryStackMark mark = object.path.size > Kilobytes(1) / sizeof(u32)
            ? mmStackGetMarkNamed(stack, "fixture key")
            : mmStackGetMark(stack);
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
        if (!remoteAddEntry(stack, listing, key, isDir, object.size, REMOTE_FIXTURE_MODIFIED_TIME))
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
    Str32 dirPath = remote->dirPath;
    uptr prefixLength = 0;
    if (dirPath.size)
    {
        // NOTE: A remote path is a sequence of names below the configured root.
        uptr nameStart = 0;
        for (uptr i = 0; i <= dirPath.size; i += 1)
        {
            u32 character = i == dirPath.size ? '/' : dirPath.data[i];
            if (character == '/')
            {
                Str32 part =
                {
                    .data = dirPath.data + nameStart,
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
        Str8 dirBytes = utf8FromStr32(stack, dirPath);
        if (!dirBytes.size)
        {
            return 0;
        }
        int capacity = (int)(ArrayCount(config->path) - config->rootLength - 3);
        int length = MultiByteToWideChar(CP_UTF8, 0, (char*)dirBytes.data, (int)dirBytes.size, pattern, capacity);
        if (!length)
        {
            return 0;
        }
        wcscpy(pattern + length, L"/*");
        prefixLength = dirPath.size + 1;
    }
    else
    {
        wcscpy(pattern, L"*");
    }
    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(config->path, &entry);
    if (search == INVALID_HANDLE_VALUE)
    {
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    b32 succeeded = 1;
    do
    {
        if (!wcscmp(entry.cFileName, L".") || !wcscmp(entry.cFileName, L".."))
        {
            continue;
        }
        u8 nameBytes[MAX_PATH * UTF8_MAX_BYTES];
        int nameLength = (int)wcslen(entry.cFileName);
        int nameSize = WideCharToMultiByte(CP_UTF8, 0, entry.cFileName, nameLength, (char*)nameBytes, sizeof(nameBytes), 0, 0);
        // NOTE: A UTF-16 code unit contributes at most one UTF-32 character.
        uptr keyCapacity = prefixLength + (uptr)nameLength;
        Str32 key = {0};
        key.data = mmStackPushAligned(stack, keyCapacity * sizeof(u32), _Alignof(u32));
        if (!nameSize || !key.data)
        {
            succeeded = 0;
            break;
        }
        if (dirPath.size)
        {
            memcpy(key.data, dirPath.data, dirPath.size * sizeof(u32));
            key.data[dirPath.size] = '/';
            key.size = prefixLength;
        }
        Str8 name =
        {
            .data = nameBytes,
            .size = (uptr)nameSize,
        };
        uptr offset = 0;
        while (offset < name.size)
        {
            key.data[key.size] = utf8Decode(name, &offset);
            key.size += 1;
        }
        b32 isDir = entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        uptr size = ((u64)entry.nFileSizeHigh << 32) | entry.nFileSizeLow;
        FILETIME time = entry.ftLastWriteTime;
        // NOTE: Windows counts 100 ns ticks since 1601. Unix seconds start in 1970.
        u64 ticks = ((u64)time.dwHighDateTime << 32) | time.dwLowDateTime;
        i64 modifiedTime = (i64)(ticks / FILETIME_TICKS_PER_SECOND) - FILETIME_TO_UNIX_OFFSET_SECONDS;
        if (!remoteAddEntry(stack, listing, key, isDir, size, modifiedTime))
        {
            succeeded = 0;
            break;
        }
    } while (FindNextFileW(search, &entry));
    succeeded = succeeded && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(search);
    return succeeded;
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
                b32 succeeded = remoteListFixture(remote, listing, fixture);
                fclose(fixture);
                return succeeded;
            }
        } while (FindNextFileW(search, &entry));
        b32 isFinished = GetLastError() == ERROR_NO_MORE_FILES;
        FindClose(search);
        if (!isFinished)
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

void remoteCreate(RemoteFileSource* remote, MemoryStack stack, const char* configFileName)
{
    RemoteFileSource emptyRemote = {0};
    *remote = emptyRemote;
    remote->stack = stack;
    mmStackGetMarkNamed(&remote->stack, "remote config");
    remote->config = mmStackPush(&remote->stack, sizeof(*remote->config));
    if (remote->config)
    {
        remote->config->fileName = configFileName;
    }
    remote->listingStart = mmStackGetMark(&remote->stack);
}

void remoteStartListDir(RemoteFileSource* remote, Str32 dirPath)
{
    mmStackRewind(&remote->stack, remote->listingStart);
    mmStackGetMarkNamed(&remote->stack, "directory listing");
    Str32 dirPathCopy = {0};
    if (dirPath.size && dirPath.size <= remote->stack.size / sizeof(u32))
    {
        dirPathCopy.data = mmStackPushAligned(&remote->stack, dirPath.size * sizeof(u32), _Alignof(u32));
    }
    if (dirPathCopy.data)
    {
        // NOTE: The path can be a slice of the previous result on this stack.
        memmove(dirPathCopy.data, dirPath.data, dirPath.size * sizeof(u32));
        dirPathCopy.size = dirPath.size;
    }
    remote->dirPath = dirPathCopy;
    f64 delaySeconds = REMOTE_FAKE_DELAY_SECONDS;
    remote->startFailed = !remote->config || dirPathCopy.size != dirPath.size || !remoteReadConfig(remote->config, &delaySeconds);
    remote->listingReadySeconds = sysGetSeconds() + delaySeconds;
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
    result.hasFailed = remote->startFailed || !remoteBuildListing(remote, &result.listing);
    if (result.hasFailed)
    {
        RemoteListing emptyListing = {0};
        result.listing = emptyListing;
    }
    return result;
}

#undef MM_SCOPE_NAME
