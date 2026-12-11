#include "Ui.h"

#include <string.h>

// NOTE: Sizes in 96-DPI units; uiBegin scales them.
#define UI_PADDING 12.0f
#define UI_SPACING 6.0f
#define UI_WIDGET_HEIGHT 28.0f
#define UI_SLIDER_HEIGHT 20.0f
#define UI_SLIDER_HANDLE 12.0f
#define UI_SCROLLBAR_WIDTH 10.0f
#define UI_SCROLLBAR_MIN_THUMB 16.0f
#define UI_WHEEL_STEP 40.0f
#define UI_PLACEHOLDER_CHAR 6.0f
#define UI_PLACEHOLDER_HEIGHT 6.0f

#define UI_COLOR_WIDGET DrawColor(60, 62, 70, 255)
#define UI_COLOR_HOT DrawColor(78, 82, 94, 255)
#define UI_COLOR_ACTIVE DrawColor(48, 110, 200, 255)
#define UI_COLOR_TRACK DrawColor(44, 45, 50, 255)
#define UI_COLOR_SLIDER_TRACK DrawColor(24, 25, 28, 255)
#define UI_COLOR_FILL DrawColor(48, 110, 200, 255)
#define UI_COLOR_HANDLE DrawColor(210, 212, 218, 255)
#define UI_COLOR_TEXT DrawColor(170, 172, 180, 255)
#define UI_COLOR_POPUP DrawColor(36, 37, 42, 255)
#define UI_COLOR_NO_ICON DrawColor(120, 90, 160, 255)

u32 uiHash(Str8 data, u32 seed)
{
    // NOTE: FNV-1a. 0 means "no widget", so it is never returned.
    u32 hash = 2166136261u ^ seed;
    for (uptr i = 0; i < data.size; i += 1)
    {
        hash ^= data.data[i];
        hash *= 16777619u;
    }
    return hash ? hash : 1;
}

const char* uiWidgetTypeName(UiWidgetType type)
{
    static const char* names[UiWidgetType_Count] = {"button", "icon", "slider", "dropdown", "item", "scroll", "scrollbar"};
    return type < UiWidgetType_Count ? names[type] : "?";
}

static u32 uiMakeId(UiContext* ui, Str8 label)
{
    return uiHash(label, ui->idCount ? ui->ids[ui->idCount - 1] : 0);
}

static u32 uiParentId(UiContext* ui)
{
    return ui->idCount ? ui->ids[ui->idCount - 1] : 0;
}

static void uiPushRawId(UiContext* ui, u32 id)
{
    if (ui->idCount == UI_MAX_DEPTH)
    {
        InvalidPath;
        return;
    }
    ui->ids[ui->idCount++] = id;
}

void uiPushId(UiContext* ui, Str8 label)
{
    uiPushRawId(ui, uiMakeId(ui, label));
}

void uiPushIndex(UiContext* ui, u32 index)
{
    uiPushRawId(ui, uiHash((Str8){(u8*)&index, sizeof(index)}, uiParentId(ui)));
}

void uiPopId(UiContext* ui)
{
    Assert(ui->idCount > 0);
    ui->idCount -= 1;
}

static b32 uiRectContains(UiRect r, Vector2 p)
{
    return p.x >= r.x && p.y >= r.y && p.x < r.x + r.w && p.y < r.y + r.h;
}

static DrawRect uiClip(UiContext* ui)
{
    return ui->clips[ui->clipCount - 1];
}

static UiRect uiIntersectClip(UiRect r, DrawRect clip)
{
    f32 x0 = fMax(r.x, (f32)clip.x0);
    f32 y0 = fMax(r.y, (f32)clip.y0);
    f32 x1 = fMin(r.x + r.w, (f32)clip.x1);
    f32 y1 = fMin(r.y + r.h, (f32)clip.y1);
    UiRect result = {x0, y0, fMax(x1 - x0, 0.0f), fMax(y1 - y0, 0.0f)};
    return result;
}

static void uiPushClip(UiContext* ui, UiRect r)
{
    if (ui->clipCount == UI_MAX_DEPTH)
    {
        InvalidPath;
        return;
    }
    UiRect cut = uiIntersectClip(r, uiClip(ui));
    DrawRect clip = {(i32)cut.x, (i32)cut.y, (i32)(cut.x + cut.w), (i32)(cut.y + cut.h)};
    ui->clips[ui->clipCount++] = clip;
}

static void uiPopClip(UiContext* ui)
{
    Assert(ui->clipCount > 1);
    ui->clipCount -= 1;
}

// NOTE: The mouse is over r, inside the clip, and no open popup sits in front of the widget.
static b32 uiHovered(UiContext* ui, u32 id, UiRect r)
{
    if (ui->popup.owner && ui->popup.owner != id)
    {
        return 0;
    }
    Vector2 mouse = ui->input->mouse;
    return uiRectContains(r, mouse) && uiRectContains(uiIntersectClip(r, uiClip(ui)), mouse);
}

static b32 uiPressed(UiContext* ui)
{
    return ui->input->mouseButtons[MouseButton_Left].pressCount > 0;
}

// NOTE: A release that a later press in the same update cancelled doesn't count: the button is down again.
static b32 uiReleased(UiContext* ui)
{
    ButtonState* left = &ui->input->mouseButtons[MouseButton_Left];
    return left->releaseCount > 0 && !left->down;
}

static void uiSetActive(UiContext* ui, u32 id)
{
    ui->active = id;
    ui->activeSeen = 1;
    ui->changed = 1;
}

// NOTE: Returns the label's copy in the frame's label buffer (empty when the buffer is full).
static Str8 uiRecord(UiContext* ui, u32 id, UiWidgetType type, Str8 label, UiRect rect, u32 flags, f32 value)
{
    UiFrameWidgets* frame = ui->current;
#if BUILD_DEBUG
    for (u32 i = 0; i < frame->count; i += 1)
    {
        // NOTE: Two widgets with one ID share hot/active state. Give one a different label or uiPushId around it.
        Assert(frame->widgets[i].id != id);
    }
#endif
    if (frame->count == UI_MAX_WIDGETS)
    {
        InvalidPath;
        return (Str8){0};
    }
    if (id == ui->active)
    {
        ui->activeSeen = 1;
        flags |= UiWidgetFlag_Active;
    }

    UiWidget* widget = &frame->widgets[frame->count++];
    widget->id = id;
    widget->parent = uiParentId(ui);
    widget->type = type;
    widget->rect = rect;
    widget->visible = uiIntersectClip(rect, uiClip(ui));
    widget->flags = flags | (widget->visible.w <= 0.0f || widget->visible.h <= 0.0f ? UiWidgetFlag_Hidden : 0);
    widget->value = value;
    widget->label = (Str8){0};
    if (label.size <= UI_MAX_LABEL_BYTES - frame->labelBytes)
    {
        widget->label = (Str8){frame->labels + frame->labelBytes, label.size};
        for (uptr i = 0; i < label.size; i += 1)
        {
            frame->labels[frame->labelBytes + i] = label.data[i];
        }
        frame->labelBytes += label.size;
    }
    return widget->label;
}

// Drawing. Everything goes through these, so the clip and texture state is set in one place.

static void uiDrawQuad(UiContext* ui, UiRect r, u32 texture, u32 color)
{
    rListSetState(ui->list, uiClip(ui), texture);
    DrawVertex vertices[4] =
    {
        {MakeVector2(r.x, r.y), MakeVector2(0.0f, 0.0f), color},
        {MakeVector2(r.x + r.w, r.y), MakeVector2(1.0f, 0.0f), color},
        {MakeVector2(r.x + r.w, r.y + r.h), MakeVector2(1.0f, 1.0f), color},
        {MakeVector2(r.x, r.y + r.h), MakeVector2(0.0f, 1.0f), color},
    };
    u32 indices[6] = {0, 1, 2, 0, 2, 3};
    rListPush(ui->list, vertices, 4, indices, 6);
}

static void uiDrawRect(UiContext* ui, UiRect r, u32 color)
{
    uiDrawQuad(ui, r, RENDER_WHITE_TEXTURE, color);
}

// NOTE: Draws the icon at its size, centered vertically in r, and returns its width. A missing icon gets a placeholder square.
static f32 uiDrawIcon(UiContext* ui, UiIcon icon, f32 x, UiRect r)
{
    f32 w = (f32)icon.width * ui->scale;
    f32 h = (f32)icon.height * ui->scale;
    if (icon.width == 0 || icon.height == 0)
    {
        w = 16.0f * ui->scale;
        h = w;
    }
    UiRect iconRect = {fFloor(x), fFloor(r.y + (r.h - h) * 0.5f), w, h};
    if (icon.width == 0 || icon.texture == RENDER_WHITE_TEXTURE)
    {
        uiDrawRect(ui, iconRect, UI_COLOR_NO_ICON);
    }
    else
    {
        uiDrawQuad(ui, iconRect, icon.texture, DrawColor(255, 255, 255, 255));
    }
    return w;
}

// NOTE: Stands in for text until there is a font: a bar as wide as the label would roughly be, cut at maxX.
static void uiDrawTextPlaceholder(UiContext* ui, Str8 label, f32 x, f32 maxX, UiRect r)
{
    f32 w = fMin((f32)label.size * UI_PLACEHOLDER_CHAR * ui->scale, maxX - x);
    f32 h = UI_PLACEHOLDER_HEIGHT * ui->scale;
    if (w > 0.0f)
    {
        uiDrawRect(ui, (UiRect){fFloor(x), fFloor(r.y + (r.h - h) * 0.5f), fFloor(w), fFloor(h)}, UI_COLOR_TEXT);
    }
}

// Layout.

static UiLayout* uiLayout(UiContext* ui)
{
    return &ui->layouts[ui->layoutCount - 1];
}

static void uiPushLayout(UiContext* ui, UiRect rect, b32 row)
{
    if (ui->layoutCount == UI_MAX_DEPTH)
    {
        InvalidPath;
        return;
    }
    ui->layouts[ui->layoutCount++] = (UiLayout){rect, rect.x, rect.y, row, 0.0f};
}

// NOTE: Takes the next rect from the current row or column. width and height are pixels. Width 0 fills what is
// left of the row or column; height 0 fills what is left of a column with a height (the window's, not a scrollview's).
static UiRect uiLayoutNext(UiContext* ui, f32 width, f32 height)
{
    UiLayout* layout = uiLayout(ui);
    f32 spacing = UI_SPACING * ui->scale;
    f32 w = width > 0.0f ? width : layout->rect.x + layout->rect.w - layout->x;
    f32 h = height > 0.0f || layout->row ? height : layout->rect.y + layout->rect.h - layout->y;
    UiRect r = {fFloor(layout->x), fFloor(layout->y), fFloor(fMax(w, 0.0f)), fFloor(fMax(h, 0.0f))};
    if (layout->row)
    {
        layout->x += r.w + spacing;
        layout->rowHeight = fMax(layout->rowHeight, r.h);
    }
    else
    {
        layout->y += r.h + spacing;
    }
    return r;
}

void uiBeginRow(UiContext* ui)
{
    UiLayout* parent = uiLayout(ui);
    UiRect rect = {parent->x, parent->y, parent->rect.x + parent->rect.w - parent->x, 0.0f};
    uiPushLayout(ui, rect, 1);
}

void uiEndRow(UiContext* ui)
{
    Assert(ui->layoutCount > 1 && uiLayout(ui)->row);
    UiLayout row = *uiLayout(ui);
    ui->layoutCount -= 1;
    if (row.rowHeight <= 0.0f)
    {
        // NOTE: An empty row takes no space. Passing height 0 on would mean "fill the column".
        return;
    }
    f32 usedWidth = fMax(row.x - row.rect.x - UI_SPACING * ui->scale, 0.0f);
    // NOTE: A row is one widget to its parent.
    uiLayoutNext(ui, fMax(usedWidth, 1.0f), row.rowHeight);
}

void uiBegin(UiContext* ui, PlatformInput* input, DrawList* list)
{
    if (!ui->current)
    {
        ui->current = &ui->frames[0];
        ui->last = &ui->frames[1];
    }
    ui->input = input;
    ui->list = list;
    ui->scale = input->dpiScale > 0.0f ? input->dpiScale : 1.0f;
    ui->changed = 0;
    ui->activeSeen = 0;
    ui->popup.ownerSeen = 0;
    ui->wheelTargetNext = 0;
    ui->current->count = 0;
    ui->current->labelBytes = 0;
    ui->idCount = 0;
    ui->scrollCount = 0;

    DrawRect window = {0, 0, (i32)input->windowWidth, (i32)input->windowHeight};
    rListReset(list, window);
    ui->clips[0] = window;
    ui->clipCount = 1;

    f32 padding = UI_PADDING * ui->scale;
    UiRect area = {padding, padding, fMax((f32)input->windowWidth - 2.0f * padding, 0.0f), fMax((f32)input->windowHeight - 2.0f * padding, 0.0f)};
    ui->layoutCount = 0;
    uiPushLayout(ui, area, 0);
}

static void uiDrawPopup(UiContext* ui)
{
    UiPopup* popup = &ui->popup;
    f32 itemHeight = UI_WIDGET_HEIGHT * ui->scale;
    f32 pad = UI_SPACING * ui->scale;
    // NOTE: On top of everything and outside any scrollview's clip.
    ui->clipCount = 1;
    uiDrawRect(ui, popup->rect, UI_COLOR_POPUP);
    for (u32 i = 0; i < popup->itemCount; i += 1)
    {
        UiRect r = {popup->rect.x, popup->rect.y + (f32)i * itemHeight, popup->rect.w, itemHeight};
        if ((i32)i == popup->hovered)
        {
            uiDrawRect(ui, r, UI_COLOR_HOT);
        }
        else if (i == popup->selected)
        {
            uiDrawRect(ui, r, UI_COLOR_WIDGET);
        }
        f32 x = r.x + pad;
        x += uiDrawIcon(ui, popup->items[i].icon, x, r) + pad;
        uiDrawTextPlaceholder(ui, popup->items[i].label, x, r.x + r.w - pad, r);
    }
}

b32 uiEnd(UiContext* ui)
{
    Assert(ui->idCount == 0 && ui->layoutCount == 1 && ui->clipCount == 1 && ui->scrollCount == 0);
    if (ui->popup.owner && !ui->popup.ownerSeen)
    {
        ui->popup.owner = 0;
        ui->changed = 1;
    }
    if (ui->popup.owner)
    {
        uiDrawPopup(ui);
    }

    // NOTE: Active ends with the mouse button, or when its widget stopped being drawn.
    if (ui->active && (!ui->activeSeen || !ui->input->mouseButtons[MouseButton_Left].down))
    {
        ui->active = 0;
        ui->changed = 1;
    }
    if (ui->wheelTarget != ui->wheelTargetNext)
    {
        ui->wheelTarget = ui->wheelTargetNext;
    }

    UiFrameWidgets* finished = ui->current;
    ui->current = ui->last;
    ui->last = finished;
    ui->frame += 1;
    return ui->changed;
}

const UiWidget* uiFindWidget(UiContext* ui, u32 id, Str8 label)
{
    if (!ui->last)
    {
        return 0;
    }
    for (u32 i = 0; i < ui->last->count; i += 1)
    {
        const UiWidget* widget = &ui->last->widgets[i];
        if (id ? widget->id == id : (widget->label.size == label.size && memcmp(widget->label.data, label.data, label.size) == 0))
        {
            return widget;
        }
    }
    return 0;
}

// Widgets.

// NOTE: icon is 0 for a button without one; an icon that failed to load still gets its placeholder square.
static b32 uiButtonWithIcon(UiContext* ui, Str8 label, const UiIcon* icon, f32 width)
{
    u32 id = uiMakeId(ui, label);
    UiRect r = uiLayoutNext(ui, width * ui->scale, UI_WIDGET_HEIGHT * ui->scale);
    b32 hovered = uiHovered(ui, id, r);
    if (hovered && uiPressed(ui) && !ui->active)
    {
        uiSetActive(ui, id);
    }
    b32 clicked = ui->active == id && uiReleased(ui) && hovered;
    if (clicked)
    {
        ui->changed = 1;
    }

    b32 hot = hovered && (!ui->active || ui->active == id);
    u32 color = ui->active == id ? UI_COLOR_ACTIVE : hot ? UI_COLOR_HOT : UI_COLOR_WIDGET;
    uiDrawRect(ui, r, color);
    f32 pad = UI_SPACING * ui->scale;
    f32 x = r.x + pad;
    if (icon)
    {
        x += uiDrawIcon(ui, *icon, x, r) + pad;
    }
    uiDrawTextPlaceholder(ui, label, x, r.x + r.w - pad, r);
    uiRecord(ui, id, UiWidgetType_Button, label, r, hot ? UiWidgetFlag_Hot : 0, 0.0f);
    return clicked;
}

b32 uiButton(UiContext* ui, Str8 label, f32 width)
{
    return uiButtonWithIcon(ui, label, 0, width);
}

b32 uiIconButton(UiContext* ui, Str8 label, UiIcon icon, f32 width)
{
    return uiButtonWithIcon(ui, label, &icon, width);
}

void uiIcon(UiContext* ui, Str8 label, UiIcon icon)
{
    u32 id = uiMakeId(ui, label);
    f32 w = (f32)(icon.width ? icon.width : 16) * ui->scale;
    f32 h = (f32)(icon.height ? icon.height : 16) * ui->scale;
    UiRect r = uiLayoutNext(ui, w, h);
    uiDrawIcon(ui, icon, r.x, r);
    uiRecord(ui, id, UiWidgetType_Icon, label, r, uiHovered(ui, id, r) ? UiWidgetFlag_Hot : 0, (f32)icon.texture);
}

b32 uiSlider(UiContext* ui, Str8 label, f32* value, f32 min, f32 max, f32 width)
{
    Assert(max > min);
    u32 id = uiMakeId(ui, label);
    UiRect r = uiLayoutNext(ui, width * ui->scale, UI_SLIDER_HEIGHT * ui->scale);
    f32 handleW = UI_SLIDER_HANDLE * ui->scale;
    b32 hovered = uiHovered(ui, id, r);
    if (hovered && uiPressed(ui) && !ui->active)
    {
        uiSetActive(ui, id);
    }

    f32 old = *value;
    if (ui->active == id && r.w > handleW)
    {
        f32 t = fClamp(0.0f, (ui->input->mouse.x - r.x - 0.5f * handleW) / (r.w - handleW), 1.0f);
        *value = min + t * (max - min);
    }
    b32 changed = *value != old;
    if (changed)
    {
        ui->changed = 1;
    }

    f32 t = fClamp(0.0f, (*value - min) / (max - min), 1.0f);
    f32 handleX = fFloor(r.x + t * (r.w - handleW));
    f32 trackH = fFloor(r.h / 3.0f);
    UiRect track = {r.x, r.y + fFloor((r.h - trackH) * 0.5f), r.w, trackH};
    uiDrawRect(ui, track, UI_COLOR_SLIDER_TRACK);
    uiDrawRect(ui, (UiRect){track.x, track.y, handleX - r.x + 0.5f * handleW, track.h}, UI_COLOR_FILL);
    b32 hot = hovered && (!ui->active || ui->active == id);
    uiDrawRect(ui, (UiRect){handleX, r.y, handleW, r.h}, ui->active == id ? UI_COLOR_ACTIVE : hot ? DrawColor(240, 242, 248, 255) : UI_COLOR_HANDLE);
    uiRecord(ui, id, UiWidgetType_Slider, label, r, hot ? UiWidgetFlag_Hot : 0, *value);
    return changed;
}

b32 uiDropdown(UiContext* ui, Str8 label, const UiItem* items, u32 itemCount, u32* selected, f32 width)
{
    u32 id = uiMakeId(ui, label);
    UiRect r = uiLayoutNext(ui, width * ui->scale, UI_WIDGET_HEIGHT * ui->scale);
    UiPopup* popup = &ui->popup;
    b32 open = popup->owner == id;
    b32 hovered = uiHovered(ui, id, r);
    b32 picked = 0;

    if (hovered && uiPressed(ui) && !ui->active)
    {
        // NOTE: The press toggles the list. The dropdown is active until the release so nothing else takes it.
        uiSetActive(ui, id);
        popup->owner = open ? 0 : id;
        open = !open;
    }

    if (open)
    {
        popup->ownerSeen = 1;
        f32 itemHeight = UI_WIDGET_HEIGHT * ui->scale;
        f32 listH = (f32)popup->itemCount * itemHeight;
        // NOTE: Below the button, or above it when the window is too short.
        f32 y = r.y + r.h;
        if (y + listH > (f32)ui->input->windowHeight && r.y - listH >= 0.0f)
        {
            y = r.y - listH;
        }
        popup->rect = (UiRect){r.x, y, r.w, listH};
        popup->itemCount = itemCount < UI_MAX_POPUP_ITEMS ? itemCount : UI_MAX_POPUP_ITEMS;
        popup->selected = *selected;
        popup->hovered = -1;

        // NOTE: The popup draws over everything, so its items are hit-tested against the window, not the current clip.
        uiPushRawId(ui, id);
        u32 savedClipCount = ui->clipCount;
        ui->clipCount = 1;
        Vector2 mouse = ui->input->mouse;
        for (u32 i = 0; i < popup->itemCount; i += 1)
        {
            UiRect itemRect = {r.x, y + (f32)i * itemHeight, r.w, itemHeight};
            u32 itemId = uiHash((Str8){(u8*)&i, sizeof(i)}, id);
            b32 itemHovered = uiRectContains(itemRect, mouse) && (!ui->active || ui->active == id || ui->active == itemId);
            if (itemHovered)
            {
                popup->hovered = (i32)i;
            }
            if (itemHovered && uiPressed(ui) && !ui->active)
            {
                uiSetActive(ui, itemId);
            }
            if (ui->active == itemId && uiReleased(ui) && uiRectContains(itemRect, mouse))
            {
                picked = *selected != i;
                *selected = i;
                popup->owner = 0;
                ui->changed = 1;
            }
            Str8 itemLabel = uiRecord(ui, itemId, UiWidgetType_DropdownItem, items[i].label, itemRect, itemHovered ? UiWidgetFlag_Hot : 0, (f32)i);
            popup->items[i] = (UiItem){itemLabel, items[i].icon};
        }
        ui->clipCount = savedClipCount;
        uiPopId(ui);

        // NOTE: A press anywhere else, or Escape, closes the list without picking.
        b32 pressOutside = uiPressed(ui) && !ui->active && !uiRectContains(popup->rect, mouse);
        if (pressOutside || ui->input->keys[Key_Escape].pressCount > 0)
        {
            popup->owner = 0;
            ui->changed = 1;
            if (pressOutside)
            {
                // NOTE: The press only closes; holding active stops the widget under it from taking it this frame.
                uiSetActive(ui, id);
            }
        }
        open = popup->owner == id;
    }

    b32 hot = hovered && (!ui->active || ui->active == id);
    u32 color = ui->active == id || open ? UI_COLOR_ACTIVE : hot ? UI_COLOR_HOT : UI_COLOR_WIDGET;
    uiDrawRect(ui, r, color);
    f32 pad = UI_SPACING * ui->scale;
    f32 arrow = 8.0f * ui->scale;
    f32 x = r.x + pad;
    if (*selected < itemCount)
    {
        x += uiDrawIcon(ui, items[*selected].icon, x, r) + pad;
        uiDrawTextPlaceholder(ui, items[*selected].label, x, r.x + r.w - 2.0f * pad - arrow, r);
    }
    // NOTE: A down-pointing triangle at the right edge.
    f32 ax = r.x + r.w - pad - arrow;
    f32 ay = r.y + fFloor((r.h - 0.5f * arrow) * 0.5f);
    rListSetState(ui->list, uiClip(ui), RENDER_WHITE_TEXTURE);
    DrawVertex vertices[3] =
    {
        {MakeVector2(ax, ay), MakeVector2(0.0f, 0.0f), UI_COLOR_HANDLE},
        {MakeVector2(ax + arrow, ay), MakeVector2(0.0f, 0.0f), UI_COLOR_HANDLE},
        {MakeVector2(ax + 0.5f * arrow, ay + 0.5f * arrow), MakeVector2(0.0f, 0.0f), UI_COLOR_HANDLE},
    };
    u32 indices[3] = {0, 1, 2};
    rListPush(ui->list, vertices, 3, indices, 3);

    u32 flags = (hot ? UiWidgetFlag_Hot : 0) | (open ? UiWidgetFlag_Open : 0);
    uiRecord(ui, id, UiWidgetType_Dropdown, label, r, flags, (f32)*selected);
    return picked;
}

void uiBeginScroll(UiContext* ui, Str8 label, UiScroll* scroll, f32 width, f32 height)
{
    if (ui->scrollCount == UI_MAX_DEPTH)
    {
        InvalidPath;
        return;
    }
    u32 id = uiMakeId(ui, label);
    UiRect r = uiLayoutNext(ui, width * ui->scale, height * ui->scale);
    f32 barW = UI_SCROLLBAR_WIDTH * ui->scale;
    UiRect content = {r.x, r.y, fMax(r.w - barW, 0.0f), r.h};
    UiRect bar = {r.x + content.w, r.y, r.w - content.w, r.h};

    // NOTE: The content height is last frame's, so a list that grew this frame scrolls fully only from the next one.
    f32 maxOffset = fMax(scroll->contentHeight - r.h, 0.0f);
    if (ui->wheelTarget == id && ui->input->wheel != 0.0f && !ui->popup.owner)
    {
        scroll->offset -= ui->input->wheel * UI_WHEEL_STEP * ui->scale;
        ui->changed = 1;
    }

    u32 barId = uiHash(Str8Lit("#scrollbar"), id);
    f32 thumbH = maxOffset > 0.0f ? fMax(r.h * r.h / scroll->contentHeight, UI_SCROLLBAR_MIN_THUMB * ui->scale) : r.h;
    thumbH = fMin(thumbH, r.h);
    f32 travel = r.h - thumbH;
    scroll->offset = fClamp(0.0f, scroll->offset, maxOffset);
    f32 thumbY = r.y + (maxOffset > 0.0f ? scroll->offset / maxOffset * travel : 0.0f);
    b32 barHovered = uiHovered(ui, barId, bar);
    if (barHovered && uiPressed(ui) && !ui->active && maxOffset > 0.0f)
    {
        // NOTE: Grabbing the thumb keeps the grab point under the mouse; a press on the track centres the thumb there first.
        f32 mouseY = ui->input->mouse.y;
        b32 onThumb = mouseY >= thumbY && mouseY < thumbY + thumbH;
        ui->grab = onThumb ? mouseY - thumbY : 0.5f * thumbH;
        uiSetActive(ui, barId);
    }
    if (ui->active == barId && travel > 0.0f)
    {
        f32 old = scroll->offset;
        f32 t = fClamp(0.0f, (ui->input->mouse.y - ui->grab - r.y) / travel, 1.0f);
        scroll->offset = t * maxOffset;
        thumbY = r.y + t * travel;
        if (scroll->offset != old)
        {
            ui->changed = 1;
        }
    }

    uiDrawRect(ui, r, UI_COLOR_TRACK);
    if (maxOffset > 0.0f)
    {
        b32 hot = barHovered && (!ui->active || ui->active == barId);
        u32 color = ui->active == barId ? UI_COLOR_ACTIVE : hot ? UI_COLOR_HOT : UI_COLOR_WIDGET;
        uiDrawRect(ui, (UiRect){bar.x, fFloor(thumbY), bar.w, fFloor(thumbH)}, color);
    }
    uiRecord(ui, id, UiWidgetType_Scroll, label, r, 0, scroll->offset);
    uiPushRawId(ui, id);
    uiRecord(ui, barId, UiWidgetType_Scrollbar, Str8Lit("#scrollbar"), bar, barHovered ? UiWidgetFlag_Hot : 0, scroll->offset);

    f32 pad = UI_SPACING * ui->scale;
    f32 contentTop = r.y + pad - fFloor(scroll->offset);
    ui->scrolls[ui->scrollCount++] = (UiScrollFrame){id, scroll, r, contentTop};
    uiPushClip(ui, content);
    uiPushLayout(ui, (UiRect){content.x + pad, contentTop, fMax(content.w - 2.0f * pad, 0.0f), 0.0f}, 0);
}

void uiEndScroll(UiContext* ui)
{
    Assert(ui->scrollCount > 0);
    UiScrollFrame frame = ui->scrolls[--ui->scrollCount];
    UiLayout layout = *uiLayout(ui);
    ui->layoutCount -= 1;
    uiPopClip(ui);
    uiPopId(ui);

    // NOTE: Padding, the widgets, padding. The layout's y is one spacing past the last widget.
    f32 pad = UI_SPACING * ui->scale;
    f32 widgetsHeight = fMax(layout.y - frame.contentTop - UI_SPACING * ui->scale, 0.0f);
    f32 contentHeight = widgetsHeight + 2.0f * pad;
    if (frame.scroll->contentHeight != contentHeight)
    {
        frame.scroll->contentHeight = contentHeight;
        ui->changed = 1;
    }

    // NOTE: Inner scrollviews end first, so the first one to claim the mouse is the innermost.
    if (!ui->wheelTargetNext && uiRectContains(uiIntersectClip(frame.rect, uiClip(ui)), ui->input->mouse))
    {
        ui->wheelTargetNext = frame.id;
    }
}
