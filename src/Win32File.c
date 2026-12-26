#define MM_SCOPE_NAME "Platform"

#include <limits.h>

// Included by Win32Platform.c and the unit tests.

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

#undef MM_SCOPE_NAME
