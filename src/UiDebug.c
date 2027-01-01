#include "UiInternal.h"

#include <string.h>

Str8 uidbgPushFrameString(UiContext* ui, Str8 text)
{
    UiFrameWidgets* frame = ui->current;
    Str8 copy = {0};
    if (text.size <= UI_MAX_FRAME_STRING_SIZE - frame->stringsSize)
    {
        copy.data = frame->strings + frame->stringsSize;
        copy.size = text.size;
        memcpy(copy.data, text.data, text.size);
        frame->stringsSize += text.size;
    }
    return copy;
}

Str8 uidbgPushFrameStars(UiContext* ui, uptr count)
{
    UiFrameWidgets* frame = ui->current;
    Str8 stars = {0};
    if (count <= UI_MAX_FRAME_STRING_SIZE - frame->stringsSize)
    {
        stars.data = frame->strings + frame->stringsSize;
        stars.size = count;
        for (uptr i = 0; i < count; i += 1)
        {
            stars.data[i] = '*';
        }
        frame->stringsSize += count;
    }
    return stars;
}

const UiWidget* uidbgFindWidget(UiContext* ui, u32 id)
{
    if (!ui->last)
    {
        return 0;
    }

    for (u32 i = 0; i < ui->last->count; i += 1)
    {
        if (ui->last->widgets[i].id == id)
        {
            return &ui->last->widgets[i];
        }
    }
    return 0;
}

const char* uidbgGetWidgetTypeName(UiWidgetType type)
{
    static const char* names[UiWidgetType_Count] =
    {
        "button", "icon", "slider", "dropdown", "item", "scroll", "scrollbar", "text", "field", "listitem",
        "window", "modal", "tab", "splitter", "tree", "surface", "value", "checkbox", "progress",
    };
    return type < UiWidgetType_Count ? names[type] : "?";
}
