#define MM_SCOPE_NAME "App"

#include "AppUi.h"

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

void appDrawRowText(UiContext* ui, TextFont* font, Str32 text, TextAlign align, f32 width, f32 height, u32 color)
{
    TextStyle style =
    {
        .font = font,
        .size = APP_TEXT_SIZE,
        .color = color,
        .align = align,
        .valign = TextVAlign_Center,
    };
    uiText(ui, text, &style, width, height);
}

void appDrawMessage(UiContext* ui, TextFont* font, Str32 text, u32 color)
{
    TextStyle style =
    {
        .font = font,
        .size = APP_TEXT_SIZE,
        .color = color,
        .shouldWrap = 1,
    };
    uiText(ui, text, &style, 0.0f, 0.0f);
}

void appDrawCell(UiContext* ui, TextFont* font, u32 column, Str32 text, TextAlign align, f32 width, f32 height)
{
    uiPushIndex(ui, column);
    appDrawRowText(ui, font, text, align, width, height, APP_TEXT_COLOR);
    uiPopId(ui);
}

Str32 appConvertAsciiToStr32(MemoryStack* stack, const char* text, i32 length)
{
    Str32 result = {0};
    result.data = mmStackPushAligned(stack, (uptr)length * sizeof(u32), _Alignof(u32));
    if (!result.data)
    {
        return result;
    }

    for (i32 i = 0; i < length; i += 1)
    {
        result.data[i] = (u8)text[i];
    }
    result.size = (uptr)length;
    return result;
}

Str32 appFormatSize(MemoryStack* stack, uptr size)
{
    static const char* units[] = {"KB", "MB", "GB", "TB"};
    char text[32];
    i32 length = 0;

    if (size < Kilobytes(1))
    {
        length = stbsp_snprintf(text, sizeof(text), "%llu B", (unsigned long long)size);
    }
    else
    {
        f64 value = (f64)size / 1024.0;
        u32 unit = 0;
        while (value >= 1024.0 && unit + 1 < ArrayCount(units))
        {
            value /= 1024.0;
            unit += 1;
        }
        length = stbsp_snprintf(text, sizeof(text), "%.1f %s", value, units[unit]);
    }

    return appConvertAsciiToStr32(stack, text, length);
}

Str32 appGetLastPathPart(Str32 path)
{
    Str32 name = path;
    uptr nameStartIndex = path.size;

    while (nameStartIndex && path.data[nameStartIndex - 1] != '/')
    {
        nameStartIndex -= 1;
    }

    name.data += nameStartIndex;
    name.size -= nameStartIndex;
    return name;
}

#undef MM_SCOPE_NAME
