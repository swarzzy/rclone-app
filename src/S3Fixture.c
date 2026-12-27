#pragma once

// Fixture reader for the fake S3 server and the librclone test (format in README.md).
#include "Base.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S3_FIXTURE_MAX_COUNT 1000000

// NOTE: Zeroed before the first s3ReadObject. Keeps the current line between calls, for its count objects.
typedef struct S3FixtureObject
{
    char line[512];
    char* pattern; // NOTE: bucket/path in line, {n} for the copy number.
    u64 size;
    u32 count;
    u32 done;
    u32 lineNumber;
    char name[512];
    Str8 path; // NOTE: The last object's bucket/path, in name.
} S3FixtureObject;

// Reads and checks the fixture's next line into object.
static b32 s3ReadLine(FILE* fixture, S3FixtureObject* object, const char** error)
{
    char* line = object->line;
    char* readLine = fgets(line, sizeof(object->line), fixture);
    if (!readLine)
    {
        *error = ferror(fixture) ? "can't read the fixture" : 0;
        return 0;
    }

    object->lineNumber += 1;
    char* end = 0;
    unsigned long long size = strtoull(line, &end, 10);
    // NOTE: WinHTTP sends at most 4 GB in one request.
    if (line[0] < '0' || line[0] > '9' || *end != ' ' || size > UINT32_MAX)
    {
        *error = "a line doesn't start with a size in bytes and a space";
        return 0;
    }

    char* at = end + 1;
    uptr length = strcspn(at, "\r\n");
    // NOTE: A line longer than the buffer would be read as two records.
    b32 isLineCut = !at[length] && !feof(fixture);
    if (isLineCut)
    {
        *error = "a line is too long";
        return 0;
    }
    at[length] = 0;

    // NOTE: name=value fields until the path. A bucket name can't hold '=', so a field is a word with '=' before any '/'.
    object->count = 1;
    for (;;)
    {
        uptr wordLength = strcspn(at, " ");
        uptr nameLength = strcspn(at, "=/ ");
        if (at[nameLength] != '=')
        {
            break;
        }
        if (nameLength == 5 && memcmp(at, "count", 5) == 0)
        {
            char* value = at + 6;
            unsigned long count = strtoul(value, &end, 10);
            if (value[0] < '1' || value[0] > '9' || end != at + wordLength || count > S3_FIXTURE_MAX_COUNT)
            {
                *error = "count isn't a number from 1 to 1000000";
                return 0;
            }
            object->count = count;
        }
        else
        {
            *error = "unknown name=value field";
            return 0;
        }
        if (at[wordLength] != ' ')
        {
            *error = "a line has no path";
            return 0;
        }
        at += wordLength + 1;
    }

    char* slash = strchr(at, '/');
    if (!slash || slash == at || !slash[1])
    {
        *error = "a path isn't bucket/path";
        return 0;
    }

    char* number = strstr(at, "{n}");
    b32 isNumberMissing = object->count > 1 && !number;
    if (isNumberMissing || (number && number < slash))
    {
        *error = "count needs {n} in the path, after the bucket";
        return 0;
    }

    object->pattern = at;
    object->size = size;
    object->done = 0;
    return 1;
}

// Returns 0 at EOF or on a bad line (*error and object->lineNumber say why and where).
static b32 s3ReadObject(FILE* fixture, S3FixtureObject* object, const char** error)
{
    if (object->done == object->count)
    {
        b32 isLineRead = s3ReadLine(fixture, object, error);
        if (!isLineRead)
        {
            return 0;
        }
    }

    // NOTE: Every {n} becomes the copy number, from 1.
    char number[16];
    uptr numberLength = (uptr)snprintf(number, sizeof(number), "%u", object->done + 1);
    uptr length = 0;
    for (char* at = object->pattern; *at; at += 1)
    {
        b32 isNumber = at[0] == '{' && at[1] == 'n' && at[2] == '}';
        uptr partLength = isNumber ? numberLength : 1;
        if (length + partLength >= sizeof(object->name))
        {
            *error = "a path is too long";
            return 0;
        }
        memcpy(object->name + length, isNumber ? number : at, partLength);
        length += partLength;
        if (isNumber)
        {
            at += 2;
        }
    }
    object->name[length] = 0;

    object->path.data = (u8*)object->name;
    object->path.size = length;
    object->done += 1;
    return 1;
}
