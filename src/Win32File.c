#define MM_SCOPE_NAME "Platform"

#include <limits.h>
// NOTE: WIN32_LEAN_AND_MEAN leaves these out of windows.h.
#include <wincrypt.h>
#include <dpapi.h>

// Included by Win32Platform.c, the unit tests and the command-line tools, after stb_sprintf.h.

// Pushes a NUL-terminated UTF-16 copy of s with room for extraChars more characters. Returns 0
// on invalid UTF-8 or when the stack is full.
static wchar_t* win32ToWide(MemoryStack* stack, Str8 s, u32 extraChars)
{
    int count = 0;
    if (s.size > 0)
    {
        if (s.size > INT_MAX)
        {
            return 0;
        }
        count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)s.data, (int)s.size, NULL, 0);
        if (count == 0)
        {
            return 0;
        }
    }
    wchar_t* wide = mmStackPushAligned(stack, ((uptr)count + extraChars + 1) * sizeof(wchar_t), sizeof(wchar_t));
    if (!wide)
    {
        return 0;
    }
    if (count > 0)
    {
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)s.data, (int)s.size, wide, count);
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

    LARGE_INTEGER size;
    if (GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= 0xFFFFFFFF)
    {
        uptr fileSize = (uptr)size.QuadPart;
        mmStackGetMarkNamed(stack, "file buffer");
        u8* data = mmStackPushAligned(stack, fileSize, 1);
        DWORD bytesRead = 0;
        if (!fileSize || (data && ReadFile(file, data, (DWORD)fileSize, &bytesRead, NULL) && bytesRead == fileSize))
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

b32 sysWriteFile(MemoryStack* scratch, Str8 path, Str8 data)
{
    if (data.size > 0xFFFFFFFF)
    {
        return 0;
    }
    MemoryStackMark mark = mmStackGetMark(scratch);
    b32 ok = 0;
    static volatile LONG64 g_TempFileSequence;
    char suffix[40];
    i32 suffixSize = stbsp_snprintf(suffix, sizeof(suffix), ".%08x-%016llx.tmp",
        (u32)GetCurrentProcessId(), (unsigned long long)InterlockedIncrement64(&g_TempFileSequence));
    wchar_t* widePath = win32ToWide(scratch, path, 0);
    wchar_t* tempPath = win32ToWide(scratch, path, (u32)suffixSize);
    if (widePath && tempPath)
    {
        wchar_t* wideSuffix = tempPath + lstrlenW(tempPath);
        for (i32 index = 0; index <= suffixSize; index += 1)
        {
            wideSuffix[index] = (wchar_t)suffix[index];
        }
        HANDLE file = CreateFileW(tempPath, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE)
        {
            b32 written = 1;
            if (data.size > 0)
            {
                DWORD writtenSize = 0;
                written = WriteFile(file, data.data, (DWORD)data.size, &writtenSize, NULL) && writtenSize == data.size;
            }
            // NOTE: Flush before the rename, or a power cut can leave the new name pointing at empty data.
            if (written)
            {
                written = FlushFileBuffers(file);
            }
            CloseHandle(file);
            if (written)
            {
                ok = MoveFileExW(tempPath, widePath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            }
            if (!ok)
            {
                DeleteFileW(tempPath);
            }
        }
    }
    mmStackRewind(scratch, mark);
    return ok;
}

SysFile sysOpenFile(MemoryStack* scratch, Str8 path)
{
    SysFile result = {0};
    MemoryStackMark mark = mmStackGetMark(scratch);
    wchar_t* name = win32ToWide(scratch, path, 0);
    if (name)
    {
        HANDLE handle = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (handle != INVALID_HANDLE_VALUE)
        {
            LARGE_INTEGER size;
            if (GetFileSizeEx(handle, &size))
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

static b32 win32Seek(SysFile file, uptr offset)
{
    LARGE_INTEGER position;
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
    if (!win32WriteAt(*file, file->size, data))
    {
        return 0;
    }
    file->size += data.size;
    return 1;
}

b32 sysTruncateFile(SysFile* file, uptr size)
{
    if (!win32Seek(*file, size) || !SetEndOfFile(file->handle))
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
    if (!CryptProtectData(&plain, NULL, &appId, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &encrypted))
    {
        LogError("CryptProtectData failed: %u", (u32)GetLastError());
        return 0;
    }

    // NOTE: The first call's length includes the NUL, the second's doesn't.
    DWORD length = 0;
    DWORD format = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    b32 ok = CryptBinaryToStringA(encrypted.pbData, encrypted.cbData, format, NULL, &length);
    char* base64 = ok ? mmStackPush(stack, length) : 0;
    ok = base64 && CryptBinaryToStringA(encrypted.pbData, encrypted.cbData, format, base64, &length);
    LocalFree(encrypted.pbData);
    if (ok)
    {
        protectedText->data = (u8*)base64;
        protectedText->size = length;
    }
    return ok;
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
    if (!CryptStringToBinaryA(base64, base64Length, CRYPT_STRING_BASE64, NULL, &encrypted.cbData, NULL, NULL))
    {
        return 0;
    }
    encrypted.pbData = mmStackPush(stack, encrypted.cbData);
    if (!encrypted.pbData ||
        !CryptStringToBinaryA(base64, base64Length, CRYPT_STRING_BASE64, encrypted.pbData, &encrypted.cbData, NULL, NULL))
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
    if (!CryptUnprotectData(&encrypted, NULL, &appId, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain))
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
