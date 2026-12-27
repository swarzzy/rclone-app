#define MM_SCOPE_NAME "Platform"

#include "Strings.h"

#include <limits.h>
// NOTE: WIN32_LEAN_AND_MEAN leaves these out of windows.h.
#include <wincrypt.h>
#include <dpapi.h>

// Included by Win32Platform.c and the unit tests.

// Pushes a NUL-terminated UTF-16 copy of text with room for extraCharCount more characters. Returns 0
// on invalid UTF-8 or when the stack is full.
static wchar_t* win32ToWide(MemoryStack* stack, Str8 text, u32 extraCharCount)
{
    int count = 0;
    if (text.size > 0)
    {
        if (text.size > INT_MAX)
        {
            return 0;
        }
        count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)text.data, (int)text.size, NULL, 0);
        if (count == 0)
        {
            return 0;
        }
    }

    wchar_t* wide = mmStackPushAligned(stack, ((uptr)count + extraCharCount + 1) * sizeof(wchar_t), sizeof(wchar_t));
    if (!wide)
    {
        return 0;
    }

    if (count > 0)
    {
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)text.data, (int)text.size, wide, count);
    }
    wide[count] = 0;
    return wide;
}

// TODO: Paths over MAX_PATH need a \\?\ prefix or a longPathAware manifest.
SysReadFileResult sysReadFile(MemoryStack* stack, Str8 path)
{
    SysReadFileResult result = {0};
    MemoryStackMark mark = mmStackGetMark(stack);
    wchar_t* widePath = win32ToWide(stack, path, 0);
    if (!widePath)
    {
        return result;
    }

    // NOTE: Share everything, so a file another process is writing (an rclone log) can still be read.
    HANDLE file = CreateFileW(widePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
    {
        DWORD error = GetLastError();
        result.isMissing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    mmStackRewind(stack, mark);
    if (file == INVALID_HANDLE_VALUE)
    {
        return result;
    }

    LARGE_INTEGER size = {0};
    b32 isSizeValid = GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= UINT32_MAX;
    if (isSizeValid)
    {
        uptr fileSize = (uptr)size.QuadPart;
        mmStackGetMarkNamed(stack, "file buffer");
        u8* data = mmStackPushAligned(stack, fileSize, 1);
        DWORD bytesRead = 0;
        b32 isDataRead = !fileSize || (data && ReadFile(file, data, (DWORD)fileSize, &bytesRead, NULL) && bytesRead == fileSize);
        if (isDataRead)
        {
            result.data.data = data;
            result.data.size = fileSize;
            result.wasRead = 1;
        }
    }
    CloseHandle(file);
    if (!result.wasRead)
    {
        mmStackRewind(stack, mark);
    }

    return result;
}

SysFile sysOpenFile(MemoryStack* scratch, Str8 path)
{
    SysFile result = {0};
    MemoryStackMark mark = mmStackGetMark(scratch);
    wchar_t* widePath = win32ToWide(scratch, path, 0);
    if (widePath)
    {
        HANDLE handle = CreateFileW(widePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (handle != INVALID_HANDLE_VALUE)
        {
            LARGE_INTEGER size = {0};
            b32 isSizeKnown = GetFileSizeEx(handle, &size);
            if (isSizeKnown)
            {
                result.handle = handle;
                result.size = (uptr)size.QuadPart;
            }
            else
            {
                CloseHandle(handle);
            }
        }
    }

    mmStackRewind(scratch, mark);
    return result;
}

void sysCloseFile(SysFile* file)
{
    if (file->handle)
    {
        CloseHandle(file->handle);
    }
    SysFile closed = {0};
    *file = closed;
}

SysFileInfo sysGetFileInfo(MemoryStack* scratch, Str8 path)
{
    static const i64 UNIX_EPOCH_FILETIME_100NS = 116444736000000000; // NOTE: 1970 in 100 ns since 1601.

    SysFileInfo info = {0};
    MemoryStackMark mark = mmStackGetMark(scratch);

    // NOTE: Windows takes a path of over 260 characters only behind "\\?\" (a network share's: "\\?\UNC\pc\share"), and there
    // only with "\".
    b32 isShare = path.size > 2 && path.data[0] == '\\' && path.data[1] == '\\';
    if (isShare)
    {
        path.data += 1;
        path.size -= 1;
    }
    Str8 prefix = isShare ? Str8Lit("\\\\?\\UNC") : Str8Lit("\\\\?\\");
    Str8 fullPath = str8Concat(scratch, prefix, path);
    for (uptr i = 0; i < fullPath.size; i += 1)
    {
        fullPath.data[i] = fullPath.data[i] == '/' ? '\\' : fullPath.data[i];
    }

    wchar_t* widePath = win32ToWide(scratch, fullPath, 0);
    WIN32_FILE_ATTRIBUTE_DATA attributes = {0};
    b32 isFound = widePath ? GetFileAttributesExW(widePath, GetFileExInfoStandard, &attributes) : 0;
    if (isFound)
    {
        info.isFolder = (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        info.doesExist = !info.isFolder;
        info.size = info.isFolder ? 0 : ((uptr)attributes.nFileSizeHigh << 32) | attributes.nFileSizeLow;
        FILETIME time = attributes.ftLastWriteTime;
        info.modifiedTime100ns = (i64)(((u64)time.dwHighDateTime << 32) | time.dwLowDateTime) - UNIX_EPOCH_FILETIME_100NS;
    }
    mmStackRewind(scratch, mark);
    return info;
}

static b32 win32Seek(SysFile file, uptr offset)
{
    LARGE_INTEGER position = {0};
    position.QuadPart = (i64)offset;
    return file.handle && offset <= file.size && SetFilePointerEx(file.handle, position, NULL, FILE_BEGIN);
}

b32 sysReadAt(SysFile file, uptr offset, void* data, uptr size)
{
    DWORD count = 0;
    return size <= UINT32_MAX && win32Seek(file, offset) &&
        ReadFile(file.handle, data, (DWORD)size, &count, NULL) && count == size;
}

static b32 win32WriteAt(SysFile file, uptr offset, Str8 data)
{
    DWORD count = 0;
    return data.size <= UINT32_MAX && win32Seek(file, offset) &&
        WriteFile(file.handle, data.data, (DWORD)data.size, &count, NULL) && count == data.size;
}

b32 sysWriteAt(SysFile file, uptr offset, Str8 data)
{
    Assert(offset + data.size <= file.size);
    return win32WriteAt(file, offset, data);
}

b32 sysAppendFile(SysFile* file, Str8 data)
{
    b32 isWritten = win32WriteAt(*file, file->size, data);
    if (!isWritten)
    {
        return 0;
    }
    file->size += data.size;
    return 1;
}

b32 sysTruncateFile(SysFile* file, uptr size)
{
    b32 isTruncated = win32Seek(*file, size) && SetEndOfFile(file->handle);
    if (!isTruncated)
    {
        return 0;
    }
    file->size = size;
    return 1;
}

// The app ID, mixed into every protected text (pOptionalEntropy) and needed to read it back. Generated from a seed, so its
// bytes aren't in the exe. Never change the seed or the generator: every saved key would stop decrypting.
#define WIN32_APP_ID_SIZE 32
// NOTE: volatile, so the release compiler can't compute the ID and store it as a constant.
static volatile u64 g_Win32AppIdSeed = 0xfcae924fb3c8ea33;

static void win32GenerateAppId(u8 appId[WIN32_APP_ID_SIZE])
{
    // NOTE: splitmix64.
    u64 state = g_Win32AppIdSeed;
    for (u32 offset = 0; offset < WIN32_APP_ID_SIZE; offset += sizeof(u64))
    {
        state += 0x9e3779b97f4a7c15;
        u64 mixed = state;
        mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9;
        mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111eb;
        mixed ^= mixed >> 31;
        memcpy(appId + offset, &mixed, sizeof(mixed));
    }
}

b32 sysProtectText(MemoryStack* stack, Str8 text, Str8* protectedText)
{
    if (!text.size || text.size > UINT32_MAX)
    {
        return 0;
    }

    DATA_BLOB plain =
    {
        .cbData = (DWORD)text.size,
        .pbData = text.data,
    };
    u8 appIdBytes[WIN32_APP_ID_SIZE];
    win32GenerateAppId(appIdBytes);
    DATA_BLOB appId =
    {
        .cbData = sizeof(appIdBytes),
        .pbData = appIdBytes,
    };

    DATA_BLOB encrypted = {0};
    b32 isEncrypted = CryptProtectData(&plain, NULL, &appId, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &encrypted);
    if (!isEncrypted)
    {
        LogError("CryptProtectData failed: %u", (u32)GetLastError());
        return 0;
    }

    // NOTE: The first call's length includes the NUL, the second's doesn't.
    DWORD length = 0;
    DWORD format = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    b32 isEncoded = CryptBinaryToStringA(encrypted.pbData, encrypted.cbData, format, NULL, &length);
    char* base64 = isEncoded ? mmStackPush(stack, length) : 0;
    isEncoded = base64 && CryptBinaryToStringA(encrypted.pbData, encrypted.cbData, format, base64, &length);
    LocalFree(encrypted.pbData);
    if (isEncoded)
    {
        protectedText->data = (u8*)base64;
        protectedText->size = length;
    }
    return isEncoded;
}

b32 sysUnprotectText(MemoryStack* stack, Str8 protectedText, Str8* text)
{
    // NOTE: CryptStringToBinaryA reads size 0 as "NUL-terminated".
    if (!protectedText.size || protectedText.size > UINT32_MAX)
    {
        return 0;
    }

    const char* base64 = (const char*)protectedText.data;
    DWORD base64Length = (DWORD)protectedText.size;
    DATA_BLOB encrypted = {0};
    b32 isSizeKnown = CryptStringToBinaryA(base64, base64Length, CRYPT_STRING_BASE64, NULL, &encrypted.cbData, NULL, NULL);
    if (!isSizeKnown)
    {
        return 0;
    }

    encrypted.pbData = mmStackPush(stack, encrypted.cbData);
    b32 isDecoded = encrypted.pbData &&
        CryptStringToBinaryA(base64, base64Length, CRYPT_STRING_BASE64, encrypted.pbData, &encrypted.cbData, NULL, NULL);
    if (!isDecoded)
    {
        return 0;
    }

    u8 appIdBytes[WIN32_APP_ID_SIZE];
    win32GenerateAppId(appIdBytes);
    DATA_BLOB appId =
    {
        .cbData = sizeof(appIdBytes),
        .pbData = appIdBytes,
    };

    DATA_BLOB plain = {0};
    b32 isDecrypted = CryptUnprotectData(&encrypted, NULL, &appId, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain);
    if (!isDecrypted)
    {
        LogError("CryptUnprotectData failed: %u", (u32)GetLastError());
        return 0;
    }

    u8* copy = mmStackPush(stack, plain.cbData);
    if (copy)
    {
        memcpy(copy, plain.pbData, plain.cbData);
        text->data = copy;
        text->size = plain.cbData;
    }
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    return copy != 0;
}

#undef MM_SCOPE_NAME
