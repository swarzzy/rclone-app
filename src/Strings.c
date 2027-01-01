#include "Strings.h"

#include <stdarg.h>
#include <string.h>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#endif
#include <stb/stb_sprintf.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

Str8 str8Concat(MemoryStack* stack, Str8 a, Str8 b)
{
    Str8 result = {0};
    result.data = mmStackPushAligned(stack, a.size + b.size, 1);
    if (!result.data)
    {
        return result;
    }

    result.size = a.size + b.size;
    if (a.size)
    {
        memcpy(result.data, a.data, a.size);
    }
    if (b.size)
    {
        memcpy(result.data + a.size, b.data, b.size);
    }
    return result;
}

Str8 str8Format(MemoryStack* stack, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    va_list measureArguments;
    va_copy(measureArguments, arguments);
    i32 size = stbsp_vsnprintf(0, 0, format, measureArguments);
    va_end(measureArguments);

    Str8 result = {0};
    // NOTE: stb_sprintf ends the text with a NUL.
    result.data = mmStackPushAligned(stack, (uptr)size + 1, 1);
    if (result.data)
    {
        stbsp_vsnprintf((char*)result.data, size + 1, format, arguments);
        result.size = (uptr)size;
    }
    va_end(arguments);
    return result;
}

b32 str8StartsWith(Str8 text, Str8 prefix)
{
    if (text.size < prefix.size)
    {
        return 0;
    }
    for (uptr i = 0; i < prefix.size; i += 1)
    {
        if (text.data[i] != prefix.data[i])
        {
            return 0;
        }
    }
    return 1;
}

b32 str8Equals(Str8 a, Str8 b)
{
    return a.size == b.size && str8StartsWith(a, b);
}

Str8 str8GetParentPath(Str8 path)
{
    Str8 parentPath = path;
    while (parentPath.size && parentPath.data[parentPath.size - 1] != '/')
    {
        parentPath.size -= 1;
    }
    if (parentPath.size)
    {
        parentPath.size -= 1;
    }
    return parentPath;
}

i32 str8GetHexDigitValue(u32 character)
{
    if (character >= '0' && character <= '9')
    {
        return (i32)(character - '0');
    }
    if (character >= 'a' && character <= 'f')
    {
        return (i32)(character - 'a' + 10);
    }
    if (character >= 'A' && character <= 'F')
    {
        return (i32)(character - 'A' + 10);
    }
    return -1;
}
