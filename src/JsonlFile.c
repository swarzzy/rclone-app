#define MM_SCOPE_NAME "Transfer"

#include "JsonlFile.h"

#include <string.h>

// NOTE: Store the line start plus one so zero means no record, even for an empty file.
JsonlRecordId jslAppend(SysFile* file, Str8 line, b32 flush)
{
    JsonlRecordId id = {0};
    if (!line.size || line.size > JSL_MAX_LINE_SIZE || line.data[line.size - 1] != '\n')
    {
        return id;
    }

    uptr start = file->size;
    if (!sysAppendFile(file, line) || (flush && !sysFlushFile(*file)))
    {
        sysTruncateFile(file, start);
        return id;
    }
    id.value = start + 1;
    return id;
}

b32 jslReplaceAfterPrefix(SysFile* file, JsonlRecordId id, Str8 prefix, Str8 value)
{
    if (!id.value || id.value > file->size)
    {
        return 0;
    }

    uptr start = id.value - 1;
    uptr left = file->size - start;
    u8 bytes[64];
    uptr previous = start ? 1 : 0;
    if (prefix.size > sizeof(bytes) - previous || prefix.size > left || value.size > left - prefix.size)
    {
        return 0;
    }

    // NOTE: Reject positions inside a record before modifying the file.
    if (!sysReadAt(*file, start - previous, bytes, previous + prefix.size) ||
        (previous && bytes[0] != '\n') || memcmp(bytes + previous, prefix.data, prefix.size))
    {
        return 0;
    }
    return sysWriteFileAt(*file, start + prefix.size, value) && sysFlushFile(*file);
}

b32 jslClear(SysFile* file)
{
    return file->handle && (!file->size || sysTruncateFile(file, 0));
}

b32 jslTrimTornLine(JsonlReader* reader)
{
    if (reader->failed || reader->at != reader->file->size)
    {
        return 0;
    }
    return reader->completeSize == reader->at || sysTruncateFile(reader->file, reader->completeSize);
}

typedef struct JsonlWindow
{
    uptr offset;
    uptr completeSize;
    b32 exceedsLimit;
} JsonlWindow;

static b32 jslFindWindow(SysFile file, u32 lineCount, u8* chunk, uptr chunkSize, uptr maxWindowSize, JsonlWindow* window)
{
    uptr end = file.size;
    uptr lineEnd = file.size;
    u32 newlineCount = 0;
    while (end)
    {
        uptr size = end < chunkSize ? end : chunkSize;
        end -= size;
        if (!sysReadAt(file, end, chunk, size))
        {
            return 0;
        }
        for (uptr i = size; i; i -= 1)
        {
            uptr offset = end + i;
            if (chunk[i - 1] == '\n')
            {
                if (!newlineCount)
                {
                    window->completeSize = offset;
                }
                lineEnd = offset;
                newlineCount += 1;
                if (newlineCount > lineCount)
                {
                    window->offset = offset;
                    return 1;
                }
            }

            // NOTE: Count the newline with its line. Bound an unterminated suffix too.
            uptr start = offset - 1;
            if (lineEnd - start > JSL_MAX_LINE_SIZE ||
                (newlineCount && window->completeSize - start > maxWindowSize))
            {
                window->exceedsLimit = 1;
                return 0;
            }
        }
    }
    return 1;
}

static b32 jslGetWindow(SysFile* file, MemoryStack* stack, u32 lineCount, uptr chunkSize, JsonlWindow* window)
{
    Assert(chunkSize);
    MemoryStackMark mark = mmStackGetMarkNamed(stack, "history scan");
    u8* chunk = mmStackPush(stack, chunkSize);
    JsonlWindow empty = {0};
    *window = empty;
    b32 ok = file->handle && chunk &&
        jslFindWindow(*file, lineCount, chunk, chunkSize, JSL_MAX_WINDOW_SIZE, window);
    mmStackRewind(stack, mark);
    return ok;
}

b32 jslBeginRead(JsonlReader* reader, MemoryStack* stack, SysFile* file, u32 lineCount, uptr chunkSize)
{
    JsonlWindow window = {0};
    if (lineCount && !jslGetWindow(file, stack, lineCount, chunkSize, &window))
    {
        reader->exceedsLimit = window.exceedsLimit;
        return 0;
    }

    JsonlReader start =
    {
        .file = file,
        .stack = stack,
        .chunk = mmStackPush(stack, JSL_CHUNK_SIZE),
        .line =
        {
            .data = mmStackPush(stack, JSL_MAX_LINE_SIZE),
        },
        .at = window.offset,
        .completeSize = window.offset,
        .chunkStart = window.offset,
    };
    *reader = start;
    return start.chunk && start.line.data;
}

b32 jslBeginAt(JsonlReader* reader, MemoryStack* stack, SysFile* file, JsonlRecordId id)
{
    if (!id.value || id.value > file->size || !jslBeginRead(reader, stack, file, 0, 0))
    {
        return 0;
    }

    reader->at = id.value - 1;
    reader->chunkStart = reader->at;
    reader->completeSize = reader->at;
    return 1;
}

JsonlRecordId jslNextId(const JsonlReader* reader)
{
    JsonlRecordId id =
    {
        .value = reader->completeSize + 1,
    };
    return id;
}

b32 jslNextLine(JsonlReader* reader)
{
    while (!reader->failed && reader->at < reader->file->size)
    {
        if (reader->at - reader->chunkStart == JSL_CHUNK_SIZE)
        {
            reader->chunkStart = reader->at;
        }
        uptr index = reader->at - reader->chunkStart;
        if (!index)
        {
            uptr left = reader->file->size - reader->at;
            uptr size = left < JSL_CHUNK_SIZE ? left : JSL_CHUNK_SIZE;
            if (!sysReadAt(*reader->file, reader->at, reader->chunk, size))
            {
                reader->failed = 1;
                return 0;
            }
        }

        uptr length = reader->at - reader->completeSize;
        u8 byte = reader->chunk[index];
        reader->at += 1;
        if (byte == '\n')
        {
            reader->id = jslNextId(reader);
            reader->completeSize = reader->at;
            if (length < JSL_MAX_LINE_SIZE)
            {
                reader->line.size = length;
                return 1;
            }
        }
        else if (length < JSL_MAX_LINE_SIZE)
        {
            reader->line.data[length] = byte;
        }
    }
    return 0;
}

#undef MM_SCOPE_NAME
