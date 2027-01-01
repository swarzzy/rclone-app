#define MM_SCOPE_NAME "App"

#include "AppUi.h"
#include "Strings.h"

void appDrawRowText(UiContext* ui, TextFont* font, Str8 text, TextAlign align, f32 width, f32 height, u32 color)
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

void appDrawMessage(UiContext* ui, TextFont* font, Str8 text, u32 color)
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

void appDrawCell(UiContext* ui, TextFont* font, u32 column, Str8 text, TextAlign align, f32 width, f32 height)
{
    uiPushIndex(ui, column);
    appDrawRowText(ui, font, text, align, width, height, APP_TEXT_COLOR);
    uiPopId(ui);
}

Str8 appFormatSize(MemoryStack* stack, uptr size)
{
    static const char* units[] = {"KB", "MB", "GB", "TB"};
    if (size < Kilobytes(1))
    {
        return str8Format(stack, "%llu B", (unsigned long long)size);
    }

    f64 value = (f64)size / 1024.0;
    u32 unit = 0;
    while (value >= 1024.0 && unit + 1 < ArrayCount(units))
    {
        value /= 1024.0;
        unit += 1;
    }
    return str8Format(stack, "%.1f %s", value, units[unit]);
}

Str8 appGetLastPathPart(Str8 path)
{
    Str8 name = path;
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
