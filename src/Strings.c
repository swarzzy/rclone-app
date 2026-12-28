#include "Strings.h"

#include <string.h>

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

Str32 str32Concat(MemoryStack* stack, Str32 a, Str32 b)
{
    Str32 result = {0};
    if (!a.size && !b.size)
    {
        return result;
    }
    result.data = mmStackPushAligned(stack, (a.size + b.size) * sizeof(u32), _Alignof(u32));
    if (!result.data)
    {
        return result;
    }

    result.size = a.size + b.size;
    if (a.size)
    {
        memcpy(result.data, a.data, a.size * sizeof(u32));
    }
    if (b.size)
    {
        memcpy(result.data + a.size, b.data, b.size * sizeof(u32));
    }
    return result;
}

b32 str32StartsWith(Str32 text, Str32 prefix)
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

b32 str32Equals(Str32 a, Str32 b)
{
    return a.size == b.size && str32StartsWith(a, b);
}

Str32 str32GetParentPath(Str32 path)
{
    Str32 parentPath = path;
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

i32 str32GetHexDigitValue(u32 character)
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
