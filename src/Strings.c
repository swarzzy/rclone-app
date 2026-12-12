#include "Strings.h"

b32 str32StartsWith(Str32 s, Str32 prefix)
{
    if (s.size < prefix.size)
    {
        return 0;
    }
    for (uptr i = 0; i < prefix.size; i += 1)
    {
        if (s.data[i] != prefix.data[i])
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

i32 str32HexDigit(u32 c)
{
    if (c >= '0' && c <= '9')
    {
        return (i32)(c - '0');
    }
    if (c >= 'a' && c <= 'f')
    {
        return (i32)(c - 'a' + 10);
    }
    if (c >= 'A' && c <= 'F')
    {
        return (i32)(c - 'A' + 10);
    }
    return -1;
}
