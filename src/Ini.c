#include "Ini.h"

#include <string.h>

b32 iniEquals(Str8 text, const char* literal)
{
    uptr literalSize = strlen(literal);
    return text.size == literalSize && (!literalSize || memcmp(text.data, literal, literalSize) == 0);
}

b32 iniReadNext(IniReader* reader, IniEntry* entry)
{
    if (!reader->hasStarted)
    {
        reader->hasStarted = 1;
        if (reader->remaining.size >= 3 && memcmp(reader->remaining.data, "\xEF\xBB\xBF", 3) == 0)
        {
            reader->remaining.data += 3;
            reader->remaining.size -= 3;
        }
    }

    while (reader->remaining.size)
    {
        Str8 line = reader->remaining;
        u8* newline = memchr(line.data, '\n', line.size);
        uptr consumedSize = line.size;
        if (newline)
        {
            line.size = (uptr)(newline - line.data);
            consumedSize = line.size + 1;
        }

        reader->remaining.data += consumedSize;
        reader->remaining.size -= consumedSize;
        if (line.size && line.data[line.size - 1] == '\r')
        {
            line.size -= 1;
        }
        while (line.size && (line.data[0] == ' ' || line.data[0] == '\t'))
        {
            line.data += 1;
            line.size -= 1;
        }
        if (!line.size || line.data[0] == ';' || line.data[0] == '#')
        {
            continue;
        }

        IniEntry result = {0};
        if (line.data[0] == '[')
        {
            if (line.size < 3 || line.data[line.size - 1] != ']')
            {
                reader->hasInvalidLine = 1;
                result.isSection = 1;
                *entry = result;
                return 1;
            }
            result.isSection = 1;
            result.value.data = line.data + 1;
            result.value.size = line.size - 2;
        }
        else
        {
            u8* equals = memchr(line.data, '=', line.size);
            if (!equals || equals == line.data)
            {
                reader->hasInvalidLine = 1;
                continue;
            }
            result.key.data = line.data;
            result.key.size = (uptr)(equals - line.data);
            result.value.data = equals + 1;
            result.value.size = line.size - result.key.size - 1;
        }

        *entry = result;
        return 1;
    }
    return 0;
}

static b32 iniContains(Str8 text, u8 character)
{
    return text.size && memchr(text.data, character, text.size) != 0;
}

static b32 iniIsSingleLine(Str8 text)
{
    return !iniContains(text, '\r') && !iniContains(text, '\n') && !iniContains(text, 0);
}

static void iniAppend(IniWriter* writer, Str8 text)
{
    if (text.size)
    {
        memcpy(writer->buffer + writer->size, text.data, text.size);
        writer->size += text.size;
    }
}

b32 iniWriteSection(IniWriter* writer, Str8 name)
{
    uptr available = writer->capacity - writer->size;
    if (!name.size || available < 3 || name.size > available - 3 ||
        !iniIsSingleLine(name) || iniContains(name, '[') || iniContains(name, ']'))
    {
        return 0;
    }

    iniAppend(writer, Str8Lit("["));
    iniAppend(writer, name);
    iniAppend(writer, Str8Lit("]\n"));
    return 1;
}

b32 iniWriteValue(IniWriter* writer, Str8 key, Str8 value)
{
    uptr available = writer->capacity - writer->size;
    if (!key.size || available < 2 || key.size > available - 2 || value.size > available - 2 - key.size ||
        !iniIsSingleLine(key) || !iniIsSingleLine(value) || iniContains(key, '=') ||
        key.data[0] == '[' || key.data[0] == '#' || key.data[0] == ';' ||
        key.data[0] == ' ' || key.data[0] == '\t')
    {
        return 0;
    }

    iniAppend(writer, key);
    iniAppend(writer, Str8Lit("="));
    iniAppend(writer, value);
    iniAppend(writer, Str8Lit("\n"));
    return 1;
}
