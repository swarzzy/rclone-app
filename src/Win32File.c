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

SysFileInfo sysGetFileInfo(MemoryStack* scratch, Str8 path)
{
    SysFileInfo info = {0};
    MemoryStackMark mark = mmStackGetMark(scratch);
    wchar_t* widePath = win32ToWide(scratch, path, 0);
    WIN32_FILE_ATTRIBUTE_DATA attributes = {0};
    if (widePath && GetFileAttributesExW(widePath, GetFileExInfoStandard, &attributes) &&
        !(attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    {
        FILETIME time = attributes.ftLastWriteTime;
        info.modifiedTime = ((u64)time.dwHighDateTime << 32) | time.dwLowDateTime;
        info.doesExist = 1;
        info.size = ((uptr)attributes.nFileSizeHigh << 32) | attributes.nFileSizeLow;
    }
    mmStackRewind(scratch, mark);
    return info;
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

b32 sysWriteFileAt(SysFile file, uptr offset, Str8 data)
{
    DWORD count = 0;
    return data.size <= UINT32_MAX && win32Seek(file, offset) &&
        WriteFile(file.handle, data.data, (DWORD)data.size, &count, NULL) && count == data.size;
}

b32 sysFlushFile(SysFile file)
{
    return FlushFileBuffers(file.handle);
}

b32 sysAppendFile(SysFile* file, Str8 data)
{
    if (!sysWriteFileAt(*file, file->size, data))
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
