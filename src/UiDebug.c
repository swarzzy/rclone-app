#include "UiInternal.h"

#include <string.h>

Str32 uidbgPushFrameString(UiContext* ui, Str32 s)
{
    UiFrameWidgets* frame = ui->current;
    Str32 copy = {0};
    if (s.size <= UI_MAX_FRAME_STRING_CHARS - frame->stringCount)
    {
        copy.data = frame->strings + frame->stringCount;
        copy.size = s.size;
        memcpy(copy.data, s.data, s.size * sizeof(u32));
        frame->stringCount += s.size;
    }
    return copy;
}

Str32 uidbgPushFrameStars(UiContext* ui, uptr count)
{
    UiFrameWidgets* frame = ui->current;
    Str32 stars = {0};
    if (count <= UI_MAX_FRAME_STRING_CHARS - frame->stringCount)
    {
        stars.data = frame->strings + frame->stringCount;
        stars.size = count;
        for (uptr i = 0; i < count; i += 1)
        {
            stars.data[i] = '*';
        }
        frame->stringCount += count;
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

const char* uidbgWidgetTypeName(UiWidgetType type)
{
    static const char* names[UiWidgetType_Count] = {"button", "icon", "slider", "dropdown", "item", "scroll", "scrollbar", "text", "field", "listitem",
        "window", "modal", "tab", "splitter", "tree", "surface", "value", "checkbox", "progress"};
    return type < UiWidgetType_Count ? names[type] : "?";
}
