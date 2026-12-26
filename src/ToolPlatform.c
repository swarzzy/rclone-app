// The platform calls the command-line tools need, for their unity builds. Included first by PngToSdf.c and SvgToPng.c.

#include "Base.h"
#include "Platform.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <windows.h>

#define STB_SPRINTF_IMPLEMENTATION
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

// NOTE: Win32File.c logs its errors.
void sysLog(LogLevel level, const char* format, ...)
{
    (void)level;
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    printf("\n");
}

#include "Win32Memory.c"
#include "Win32File.c"

static Str8 toolGetText(const char* text)
{
    Str8 result =
    {
        .data = (u8*)text,
        .size = strlen(text),
    };
    return result;
}
