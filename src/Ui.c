#include "UiInternal.h"
#include "Utf8.h"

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
#define UI_FONT_SIZE 14.0f

#define UI_COLOR_WIDGET DrawColor(60, 62, 70, 255)
#define UI_COLOR_HOT DrawColor(78, 82, 94, 255)
#define UI_COLOR_ACTIVE DrawColor(48, 110, 200, 255)
#define UI_COLOR_TRACK DrawColor(44, 45, 50, 255)
#define UI_COLOR_SLIDER_TRACK DrawColor(24, 25, 28, 255)
#define UI_COLOR_FILL DrawColor(48, 110, 200, 255)
#define UI_COLOR_HANDLE DrawColor(210, 212, 218, 255)
#define UI_COLOR_HANDLE_HOT DrawColor(240, 242, 248, 255)
#define UI_COLOR_TEXT DrawColor(225, 227, 232, 255)
#define UI_COLOR_POPUP DrawColor(36, 37, 42, 255)
#define UI_COLOR_NO_ICON DrawColor(120, 90, 160, 255)
#define UI_COLOR_FIELD DrawColor(30, 31, 35, 255)
#define UI_COLOR_SELECTION DrawColor(48, 90, 160, 255)

static Str8 uiBytesOf(u32* value)
{
    Str8 result =
    {
        .data = (u8*)value,
        .size = sizeof(*value),
    };
    return result;
}

static UiRect uiMakeRect(f32 x, f32 y, f32 w, f32 h)
{
    UiRect result =
    {
        .x = x,
        .y = y,
        .w = w,
        .h = h,
    };
    return result;
}

UiContext* uiCreate(MemoryStack* stack, TextContext* text, TextFont* font)
{
    UiContext* ui = mmStackPush(stack, sizeof(UiContext));
    if (ui)
    {
        memset(ui, 0, sizeof(UiContext));
        ui->text = text;
        ui->font = font;
    }
    return ui;
}

u32 uiHash(Str8 data, u32 seed)
{
    // NOTE: 32-bit FNV-1a (Fowler-Noll-Vo): offset basis 2166136261, prime 16777619. 0 means "no widget", so it is
    // never returned.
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
    static const char* names[UiWidgetType_Count] = {"button", "icon", "slider", "dropdown", "item", "scroll", "scrollbar", "text", "field"};
    return type < UiWidgetType_Count ? names[type] : "?";
}

static u32 uiParentId(UiContext* ui)
{
    if (ui->idCount == 0)
    {
        return 0;
    }
    return ui->ids[ui->idCount - 1];
}

static u32 uiMakeId(UiContext* ui, Str8 label)
{
    return uiHash(label, uiParentId(ui));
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

void uiPushIndex(UiContext* ui, u32 index)
{
    u32 id = uiHash(uiBytesOf(&index), uiParentId(ui));
    uiPushRawId(ui, id);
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
    return uiMakeRect(x0, y0, fMax(x1 - x0, 0.0f), fMax(y1 - y0, 0.0f));
}

static void uiPushClip(UiContext* ui, UiRect r)
{
    if (ui->clipCount == UI_MAX_DEPTH)
    {
        InvalidPath;
        return;
    }
    UiRect cut = uiIntersectClip(r, uiClip(ui));
    DrawRect clip =
    {
        .x0 = (i32)cut.x,
        .y0 = (i32)cut.y,
        .x1 = (i32)(cut.x + cut.w),
        .y1 = (i32)(cut.y + cut.h),
    };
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
    UiRect visible = uiIntersectClip(r, uiClip(ui));
    return uiRectContains(visible, ui->input->mouse);
}

// NOTE: Hot draws the hover look: hovered, and no other widget is held.
static b32 uiIsHot(UiContext* ui, u32 id, b32 hovered)
{
    return hovered && (ui->active == 0 || ui->active == id);
}

static u32 uiWidgetColor(UiContext* ui, u32 id, b32 hot)
{
    if (ui->active == id)
    {
        return UI_COLOR_ACTIVE;
    }
    if (hot)
    {
        return UI_COLOR_HOT;
    }
    return UI_COLOR_WIDGET;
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

// NOTE: Copies s into the frame's string buffer, where the frame's widget list keeps its strings, so they outlive the
// caller's. Empty when the buffer is full.
static Str8 uiPushFrameString(UiContext* ui, Str8 s)
{
    UiFrameWidgets* frame = ui->current;
    Str8 copy = {0};
    if (s.size <= UI_MAX_LABEL_BYTES - frame->labelBytes)
    {
        copy.data = frame->labels + frame->labelBytes;
        copy.size = s.size;
        memcpy(copy.data, s.data, s.size);
        frame->labelBytes += s.size;
    }
    return copy;
}

// NOTE: count stars in the frame's string buffer: what a password field shows. Empty when the buffer is full.
static Str8 uiPushFrameStars(UiContext* ui, u32 count)
{
    UiFrameWidgets* frame = ui->current;
    Str8 stars = {0};
    if (count <= UI_MAX_LABEL_BYTES - frame->labelBytes)
    {
        stars.data = frame->labels + frame->labelBytes;
        stars.size = count;
        memset(stars.data, '*', count);
        frame->labelBytes += count;
    }
    return stars;
}

// NOTE: Adds the widget to this frame's widget list (UiFrameWidgets): its id, type, rect and state as drawn, which the
// test channel hit-tests and dumps. Returns the entry, 0 when the list is full.
static UiWidget* uiAddFrameWidget(UiContext* ui, u32 id, UiWidgetType type, Str8 label, UiRect rect, u32 flags, f32 value)
{
    UiFrameWidgets* frame = ui->current;
#if BUILD_DEBUG
    for (u32 i = 0; i < frame->count; i += 1)
    {
        // NOTE: Two widgets with one ID share hot/active state. Give one a different label or uiPushIndex around it.
        Assert(frame->widgets[i].id != id);
    }
#endif
    if (frame->count == UI_MAX_WIDGETS)
    {
        InvalidPath;
        return 0;
    }
    if (id == ui->active)
    {
        ui->activeSeen = 1;
        flags |= UiWidgetFlag_Active;
    }

    UiWidget* widget = &frame->widgets[frame->count++];
    widget->id = id;
    widget->parent = ui->container;
    widget->type = type;
    widget->rect = rect;
    widget->visible = uiIntersectClip(rect, uiClip(ui));
    if (widget->visible.w <= 0.0f || widget->visible.h <= 0.0f)
    {
        flags |= UiWidgetFlag_Hidden;
    }
    widget->flags = flags;
    widget->value = value;
    widget->label = uiPushFrameString(ui, label);
    widget->text.data = 0;
    widget->text.size = 0;
    return widget;
}

// Drawing. Everything goes through these, so the clip and texture state is set in one place.

static void uiDrawQuad(UiContext* ui, UiRect r, u32 texture, u32 color)
{
    rListSetState(ui->list, uiClip(ui), texture, DrawShader_Textured);
    DrawVertex vertices[4] =
    {
        {.position = MakeVector2(r.x, r.y), .uv = MakeVector2(0.0f, 0.0f), .color = color},
        {.position = MakeVector2(r.x + r.w, r.y), .uv = MakeVector2(1.0f, 0.0f), .color = color},
        {.position = MakeVector2(r.x + r.w, r.y + r.h), .uv = MakeVector2(1.0f, 1.0f), .color = color},
        {.position = MakeVector2(r.x, r.y + r.h), .uv = MakeVector2(0.0f, 1.0f), .color = color},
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
    f32 y = fFloor(r.y + (r.h - h) * 0.5f);
    UiRect iconRect = uiMakeRect(fFloor(x), y, w, h);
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

static TextBox uiTextBox(UiRect r)
{
    TextBox box =
    {
        .x = r.x,
        .y = r.y,
        .w = r.w,
        .h = r.h,
    };
    return box;
}

// NOTE: The label on one line from x, centred vertically in r and cut at maxX.
static void uiDrawLabel(UiContext* ui, Str8 label, f32 x, f32 maxX, UiRect r)
{
    if (!ui->text || maxX <= x)
    {
        return;
    }
    TextStyle style =
    {
        .font = ui->font,
        .size = UI_FONT_SIZE,
        .color = UI_COLOR_TEXT,
        .valign = TextVAlign_Center,
        .scale = ui->scale,
    };
    UiRect box = uiMakeRect(x, r.y, maxX - x, r.h);
    uiPushClip(ui, box);
    txtDraw(ui->text, ui->list, uiClip(ui), label, &style, uiTextBox(box));
    uiPopClip(ui);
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
    UiLayout layout =
    {
        .rect = rect,
        .x = rect.x,
        .y = rect.y,
        .row = row,
    };
    ui->layouts[ui->layoutCount++] = layout;
}

// NOTE: Pixels; 0 is what is left of the row or column.
static f32 uiLayoutWidth(UiContext* ui, f32 width)
{
    if (width > 0.0f)
    {
        return width;
    }
    UiLayout* layout = uiLayout(ui);
    return layout->rect.x + layout->rect.w - layout->x;
}

// NOTE: Takes the next rect from the current row or column. width and height are pixels. Width 0 fills what is
// left of the row or column; height 0 fills what is left of a column with a height (the window's, not a scrollview's).
static UiRect uiLayoutNext(UiContext* ui, f32 width, f32 height)
{
    UiLayout* layout = uiLayout(ui);
    f32 spacing = UI_SPACING * ui->scale;
    f32 w = uiLayoutWidth(ui, width);
    f32 h = height;
    if (h <= 0.0f && !layout->row)
    {
        h = layout->rect.y + layout->rect.h - layout->y;
    }
    UiRect r = uiMakeRect(fFloor(layout->x), fFloor(layout->y), fFloor(fMax(w, 0.0f)), fFloor(fMax(h, 0.0f)));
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
    f32 width = parent->rect.x + parent->rect.w - parent->x;
    UiRect rect = uiMakeRect(parent->x, parent->y, width, 0.0f);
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

void uiBegin(UiContext* ui, SysInput* input, DrawList* list)
{
    if (!ui->current)
    {
        ui->current = &ui->frames[0];
        ui->last = &ui->frames[1];
    }
    ui->input = input;
    ui->list = list;
    ui->scale = 1.0f;
    if (input->dpiScale > 0.0f)
    {
        ui->scale = input->dpiScale;
    }
    ui->changed = 0;
    ui->activeSeen = 0;
    ui->popup.ownerSeen = 0;
    ui->field.seen = 0;
    ui->copied = 0;
    ui->wheelTargetNext = 0;
    ui->current->count = 0;
    ui->current->labelBytes = 0;
    ui->idCount = 0;
    ui->scrollCount = 0;
    ui->container = 0;
    if (ui->text)
    {
        txtBeginFrame(ui->text);
    }

    DrawRect window =
    {
        .x1 = (i32)input->windowWidth,
        .y1 = (i32)input->windowHeight,
    };
    rListReset(list, window);
    ui->clips[0] = window;
    ui->clipCount = 1;

    f32 padding = UI_PADDING * ui->scale;
    f32 areaW = fMax((f32)input->windowWidth - 2.0f * padding, 0.0f);
    f32 areaH = fMax((f32)input->windowHeight - 2.0f * padding, 0.0f);
    UiRect area = uiMakeRect(padding, padding, areaW, areaH);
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
        UiRect r = uiMakeRect(popup->rect.x, popup->rect.y + (f32)i * itemHeight, popup->rect.w, itemHeight);
        if ((i32)i == popup->hovered)
        {
            uiDrawRect(ui, r, UI_COLOR_HOT);
        }
        else if (i == popup->selected)
        {
            uiDrawRect(ui, r, UI_COLOR_WIDGET);
        }
        f32 x = r.x + pad;
        if (popup->items[i].icon.width > 0)
        {
            x += uiDrawIcon(ui, popup->items[i].icon, x, r) + pad;
        }
        uiDrawLabel(ui, popup->items[i].label, x, r.x + r.w - pad, r);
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
    // NOTE: Glyphs that didn't fit the atlas were skipped; the atlas starts over next frame, so draw one more.
    if (ui->text && txtEndFrame(ui->text))
    {
        ui->changed = 1;
    }

    if (ui->field.id && !ui->field.seen)
    {
        ui->field.id = 0;
        ui->changed = 1;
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

const UiWidget* uiFindWidget(UiContext* ui, u32 id)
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

    b32 hot = uiIsHot(ui, id, hovered);
    uiDrawRect(ui, r, uiWidgetColor(ui, id, hot));
    f32 pad = UI_SPACING * ui->scale;
    f32 x = r.x + pad;
    if (icon)
    {
        x += uiDrawIcon(ui, *icon, x, r) + pad;
    }
    uiDrawLabel(ui, label, x, r.x + r.w - pad, r);
    u32 flags = hot ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Button, label, r, flags, 0.0f);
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
    // NOTE: A missing icon takes the 16x16 placeholder's space.
    u32 iconW = 16;
    u32 iconH = 16;
    if (icon.width > 0 && icon.height > 0)
    {
        iconW = icon.width;
        iconH = icon.height;
    }
    UiRect r = uiLayoutNext(ui, (f32)iconW * ui->scale, (f32)iconH * ui->scale);
    uiDrawIcon(ui, icon, r.x, r);
    u32 flags = uiHovered(ui, id, r) ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Icon, label, r, flags, (f32)icon.texture);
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
        // NOTE: The handle's centre follows the mouse.
        f32 handleLeft = ui->input->mouse.x - 0.5f * handleW;
        f32 t = fClamp(0.0f, (handleLeft - r.x) / (r.w - handleW), 1.0f);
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
    UiRect track = uiMakeRect(r.x, r.y + fFloor((r.h - trackH) * 0.5f), r.w, trackH);
    UiRect fill = uiMakeRect(track.x, track.y, handleX - r.x + 0.5f * handleW, track.h);
    UiRect handle = uiMakeRect(handleX, r.y, handleW, r.h);
    b32 hot = uiIsHot(ui, id, hovered);
    u32 handleColor = UI_COLOR_HANDLE;
    if (ui->active == id)
    {
        handleColor = UI_COLOR_ACTIVE;
    }
    else if (hot)
    {
        handleColor = UI_COLOR_HANDLE_HOT;
    }
    uiDrawRect(ui, track, UI_COLOR_SLIDER_TRACK);
    uiDrawRect(ui, fill, UI_COLOR_FILL);
    uiDrawRect(ui, handle, handleColor);
    u32 flags = hot ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Slider, label, r, flags, *value);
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
        open = !open;
        popup->owner = open ? id : 0;
    }

    if (open)
    {
        popup->ownerSeen = 1;
        popup->itemCount = itemCount;
        if (popup->itemCount > UI_MAX_POPUP_ITEMS)
        {
            popup->itemCount = UI_MAX_POPUP_ITEMS;
        }
        f32 itemHeight = UI_WIDGET_HEIGHT * ui->scale;
        f32 listH = (f32)popup->itemCount * itemHeight;
        // NOTE: Below the button, or above it when the window is too short.
        f32 y = r.y + r.h;
        if (y + listH > (f32)ui->input->windowHeight && r.y - listH >= 0.0f)
        {
            y = r.y - listH;
        }
        popup->rect = uiMakeRect(r.x, y, r.w, listH);
        popup->selected = *selected;
        popup->hovered = -1;

        // NOTE: The popup draws over everything, so its items are hit-tested against the window, not the current clip.
        uiPushRawId(ui, id);
        u32 savedClipCount = ui->clipCount;
        ui->clipCount = 1;
        u32 savedContainer = ui->container;
        ui->container = id;
        Vector2 mouse = ui->input->mouse;
        for (u32 i = 0; i < popup->itemCount; i += 1)
        {
            UiRect itemRect = uiMakeRect(r.x, y + (f32)i * itemHeight, r.w, itemHeight);
            u32 itemId = uiHash(uiBytesOf(&i), id);
            // NOTE: The dropdown itself is active on the update that opened the list; that doesn't block hovering it.
            b32 heldElsewhere = ui->active != 0 && ui->active != id && ui->active != itemId;
            b32 itemHovered = uiRectContains(itemRect, mouse) && !heldElsewhere;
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
            u32 itemFlags = itemHovered ? UiWidgetFlag_Hot : 0;
            UiWidget* item = uiAddFrameWidget(ui, itemId, UiWidgetType_DropdownItem, items[i].label, itemRect, itemFlags, (f32)i);
            Str8 itemLabel = {0};
            if (item)
            {
                itemLabel = item->label;
            }
            popup->items[i].label = itemLabel;
            popup->items[i].icon = items[i].icon;
        }
        ui->clipCount = savedClipCount;
        ui->container = savedContainer;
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

    b32 hot = uiIsHot(ui, id, hovered);
    u32 color = uiWidgetColor(ui, id, hot);
    if (open)
    {
        color = UI_COLOR_ACTIVE;
    }
    uiDrawRect(ui, r, color);
    f32 pad = UI_SPACING * ui->scale;
    f32 arrow = 8.0f * ui->scale;
    f32 x = r.x + pad;
    if (*selected < itemCount)
    {
        if (items[*selected].icon.width > 0)
        {
            x += uiDrawIcon(ui, items[*selected].icon, x, r) + pad;
        }
        uiDrawLabel(ui, items[*selected].label, x, r.x + r.w - 2.0f * pad - arrow, r);
    }
    // NOTE: A down-pointing triangle at the right edge.
    f32 ax = r.x + r.w - pad - arrow;
    f32 ay = r.y + fFloor((r.h - 0.5f * arrow) * 0.5f);
    rListSetState(ui->list, uiClip(ui), RENDER_WHITE_TEXTURE, DrawShader_Textured);
    DrawVertex vertices[3] =
    {
        {.position = MakeVector2(ax, ay), .color = UI_COLOR_HANDLE},
        {.position = MakeVector2(ax + arrow, ay), .color = UI_COLOR_HANDLE},
        {.position = MakeVector2(ax + 0.5f * arrow, ay + 0.5f * arrow), .color = UI_COLOR_HANDLE},
    };
    u32 indices[3] = {0, 1, 2};
    rListPush(ui->list, vertices, 3, indices, 3);

    u32 flags = 0;
    if (hot)
    {
        flags |= UiWidgetFlag_Hot;
    }
    if (open)
    {
        flags |= UiWidgetFlag_Open;
    }
    uiAddFrameWidget(ui, id, UiWidgetType_Dropdown, label, r, flags, (f32)*selected);
    return picked;
}

void uiText(UiContext* ui, Str8 text, const TextStyle* style, f32 width, f32 height)
{
    u32 id = uiMakeId(ui, text);
    TextStyle scaled = *style;
    scaled.scale = ui->scale;
    f32 w = fFloor(fMax(uiLayoutWidth(ui, width * ui->scale), 0.0f));
    Vector2 size = {0};
    if (ui->text)
    {
        TextBox measureBox =
        {
            .w = w,
        };
        size = txtDraw(ui->text, 0, uiClip(ui), text, &scaled, measureBox);
    }
    f32 h = height * ui->scale;
    if (h <= 0.0f)
    {
        // NOTE: At least a pixel: height 0 would fill the column.
        h = fMax(fCeil(size.y), 1.0f);
    }
    UiRect r = uiLayoutNext(ui, w, h);
    if (ui->text)
    {
        uiPushClip(ui, r);
        txtDraw(ui->text, ui->list, uiClip(ui), text, &scaled, uiTextBox(r));
        uiPopClip(ui);
    }
    uiAddFrameWidget(ui, id, UiWidgetType_Text, text, r, 0, size.x);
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
    UiRect content = uiMakeRect(r.x, r.y, fMax(r.w - barW, 0.0f), r.h);
    UiRect bar = uiMakeRect(r.x + content.w, r.y, r.w - content.w, r.h);

    // NOTE: The content height is last frame's, so a list that grew this frame scrolls fully only from the next one.
    f32 maxOffset = fMax(scroll->contentHeight - r.h, 0.0f);
    if (ui->wheelTarget == id && ui->input->wheel != 0.0f && !ui->popup.owner)
    {
        scroll->offset -= ui->input->wheel * UI_WHEEL_STEP * ui->scale;
        ui->changed = 1;
    }

    u32 barId = uiHash(Str8Lit("#scrollbar"), id);
    scroll->offset = fClamp(0.0f, scroll->offset, maxOffset);
    // NOTE: The thumb is as tall as the visible share of the content, but never too small to grab.
    f32 thumbH = r.h;
    f32 thumbY = r.y;
    if (maxOffset > 0.0f)
    {
        thumbH = fMax(r.h * r.h / scroll->contentHeight, UI_SCROLLBAR_MIN_THUMB * ui->scale);
        thumbH = fMin(thumbH, r.h);
        thumbY = r.y + scroll->offset / maxOffset * (r.h - thumbH);
    }
    f32 travel = r.h - thumbH;
    b32 barHovered = uiHovered(ui, barId, bar);
    if (barHovered && uiPressed(ui) && !ui->active && maxOffset > 0.0f)
    {
        // NOTE: Grabbing the thumb keeps the grab point under the mouse; a press on the track centres the thumb there first.
        f32 mouseY = ui->input->mouse.y;
        ui->grab = 0.5f * thumbH;
        if (mouseY >= thumbY && mouseY < thumbY + thumbH)
        {
            ui->grab = mouseY - thumbY;
        }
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
        b32 hot = uiIsHot(ui, barId, barHovered);
        UiRect thumb = uiMakeRect(bar.x, fFloor(thumbY), bar.w, fFloor(thumbH));
        uiDrawRect(ui, thumb, uiWidgetColor(ui, barId, hot));
    }
    uiAddFrameWidget(ui, id, UiWidgetType_Scroll, label, r, 0, scroll->offset);
    uiPushRawId(ui, id);
    u32 container = ui->container;
    ui->container = id;
    u32 barFlags = barHovered ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, barId, UiWidgetType_Scrollbar, Str8Lit("#scrollbar"), bar, barFlags, scroll->offset);

    f32 pad = UI_SPACING * ui->scale;
    f32 contentTop = r.y + pad - fFloor(scroll->offset);
    UiScrollFrame frame =
    {
        .id = id,
        .scroll = scroll,
        .rect = r,
        .contentTop = contentTop,
        .container = container,
    };
    ui->scrolls[ui->scrollCount++] = frame;
    uiPushClip(ui, content);
    UiRect inner = uiMakeRect(content.x + pad, contentTop, fMax(content.w - 2.0f * pad, 0.0f), 0.0f);
    uiPushLayout(ui, inner, 0);
}

void uiEndScroll(UiContext* ui)
{
    Assert(ui->scrollCount > 0);
    UiScrollFrame frame = ui->scrolls[--ui->scrollCount];
    UiLayout layout = *uiLayout(ui);
    ui->layoutCount -= 1;
    uiPopClip(ui);
    uiPopId(ui);
    ui->container = frame.container;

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
    UiRect visible = uiIntersectClip(frame.rect, uiClip(ui));
    if (!ui->wheelTargetNext && uiRectContains(visible, ui->input->mouse))
    {
        ui->wheelTargetNext = frame.id;
    }
}

// Text fields. The caller keeps the text as UTF-8. The focused field works on it as UTF-32 (ui->field.chars): decoded
// from the caller's buffer every frame, edited by character index, encoded back when it changed.

static u32 uiUtf8Size(u32 codepoint)
{
    u8 bytes[UTF8_MAX_BYTES];
    return utf8Encode(codepoint, bytes);
}

static u32 uiCountChars(Str8 s)
{
    u32 count = 0;
    uptr at = 0;
    while (at < s.size)
    {
        utf8Decode(s, &at);
        count += 1;
    }
    return count;
}

// NOTE: Decodes the caller's text into the focused field. Broken UTF-8 becomes U+FFFD.
static void uiFieldLoad(UiFocusedField* field, UiTextBuffer* text)
{
    Str8 s =
    {
        .data = text->data,
        .size = text->size,
    };
    field->charCount = 0;
    field->byteCount = 0;
    uptr at = 0;
    while (at < s.size && field->charCount < UI_MAX_FIELD_CHARS)
    {
        u32 c = utf8Decode(s, &at);
        field->chars[field->charCount] = c;
        field->charCount += 1;
        field->byteCount += uiUtf8Size(c);
    }
    if (field->caret > field->charCount)
    {
        field->caret = field->charCount;
    }
    if (field->anchor > field->charCount)
    {
        field->anchor = field->charCount;
    }
}

// NOTE: Encodes the focused field's text back into the caller's buffer. Only text that loaded broken (each bad byte
// grew into a 3-byte U+FFFD) can outgrow the capacity; it is cut at the last character that fits.
static void uiFieldStore(UiFocusedField* field, UiTextBuffer* text)
{
    text->size = 0;
    for (u32 i = 0; i < field->charCount; i += 1)
    {
        u8 bytes[UTF8_MAX_BYTES];
        u32 size = utf8Encode(field->chars[i], bytes);
        if (text->size + size > text->capacity)
        {
            break;
        }
        memcpy(text->data + text->size, bytes, size);
        text->size += size;
    }
}

static u32 uiFieldSelectionStart(UiFocusedField* field)
{
    return field->caret < field->anchor ? field->caret : field->anchor;
}

static u32 uiFieldSelectionEnd(UiFocusedField* field)
{
    return field->caret > field->anchor ? field->caret : field->anchor;
}

static u32 uiFieldLineStart(UiFocusedField* field, u32 at)
{
    while (at > 0 && field->chars[at - 1] != '\n')
    {
        at -= 1;
    }
    return at;
}

static u32 uiFieldLineEnd(UiFocusedField* field, u32 at)
{
    while (at < field->charCount && field->chars[at] != '\n')
    {
        at += 1;
    }
    return at;
}

// NOTE: Moves the caret; without shift the selection collapses onto it.
static void uiFieldMoveCaret(UiFocusedField* field, u32 at, b32 shift)
{
    field->caret = at;
    if (!shift)
    {
        field->anchor = at;
    }
}

// NOTE: Returns 1 when there was a selection to delete.
static b32 uiFieldDeleteSelection(UiFocusedField* field)
{
    u32 start = uiFieldSelectionStart(field);
    u32 end = uiFieldSelectionEnd(field);
    if (start == end)
    {
        return 0;
    }
    for (u32 i = start; i < end; i += 1)
    {
        field->byteCount -= uiUtf8Size(field->chars[i]);
    }
    memmove(field->chars + start, field->chars + end, (field->charCount - end) * sizeof(u32));
    field->charCount -= end - start;
    field->caret = start;
    field->anchor = start;
    return 1;
}

// NOTE: Replaces the selection with src (UTF-8), minus control characters; '\n' stays in a multiline field. Stops at the
// first character whose UTF-8 doesn't fit the capacity. The caret ends after the inserted text. Returns 1 when the text
// changed.
static b32 uiFieldInsert(UiFocusedField* field, Str8 src, uptr capacity, b32 multiline)
{
    b32 deleted = uiFieldDeleteSelection(field);
    u32 at = field->caret;
    u32 tail = field->charCount - at;
    // NOTE: The tail moves to the end of the array, the insert fills the gap, then the tail moves back after it. The
    // capacity is at most UI_MAX_FIELD_CHARS bytes, so the characters always fit the array.
    memmove(field->chars + UI_MAX_FIELD_CHARS - tail, field->chars + at, tail * sizeof(u32));
    u32 inserted = 0;
    uptr next = 0;
    while (next < src.size)
    {
        u32 c = utf8Decode(src, &next);
        b32 keep = c >= 0x20 && c != 0x7F;
        if (c == '\n' && multiline)
        {
            keep = 1;
        }
        if (!keep)
        {
            continue;
        }
        u32 size = uiUtf8Size(c);
        if (field->byteCount + size > capacity)
        {
            break;
        }
        field->chars[at + inserted] = c;
        inserted += 1;
        field->byteCount += size;
    }
    memmove(field->chars + at + inserted, field->chars + UI_MAX_FIELD_CHARS - tail, tail * sizeof(u32));
    field->charCount = at + inserted + tail;
    field->caret = at + inserted;
    field->anchor = field->caret;
    return deleted || inserted > 0;
}

// NOTE: Copies the selection into the clipboard as UTF-8, as many whole characters as fit.
static void uiFieldCopy(UiContext* ui)
{
    UiFocusedField* field = &ui->field;
    ui->clipboardSize = 0;
    for (u32 i = uiFieldSelectionStart(field); i < uiFieldSelectionEnd(field); i += 1)
    {
        u8 bytes[UTF8_MAX_BYTES];
        u32 size = utf8Encode(field->chars[i], bytes);
        if (ui->clipboardSize + size > UI_MAX_CLIPBOARD)
        {
            break;
        }
        memcpy(ui->clipboard + ui->clipboardSize, bytes, size);
        ui->clipboardSize += size;
    }
    ui->copied = 1;
}

void uiSetClipboard(UiContext* ui, Str8 text)
{
    // NOTE: Whole characters only: cut before the first that doesn't fit.
    uptr size = 0;
    while (size < text.size)
    {
        uptr next = size;
        utf8Decode(text, &next);
        if (next > UI_MAX_CLIPBOARD)
        {
            break;
        }
        size = next;
    }
    memcpy(ui->clipboard, text.data, size);
    ui->clipboardSize = size;
}

Str8 uiGetCopiedText(UiContext* ui)
{
    Str8 copied = {0};
    if (ui->copied)
    {
        copied.data = ui->clipboard;
        copied.size = ui->clipboardSize;
    }
    return copied;
}

// NOTE: AltGr arrives as Ctrl+Alt, so a shortcut is Ctrl without Alt, and AltGr letters still type.
static b32 uiCtrlDown(SysInput* input)
{
    return input->keys[Key_Ctrl].down && !input->keys[Key_Alt].down;
}

b32 uiWantsPaste(UiContext* ui, SysInput* input)
{
    return ui->field.id && uiCtrlDown(input) && input->keys[Key_V].pressCount > 0;
}

static TextStyle uiFieldStyle(UiContext* ui)
{
    TextStyle style =
    {
        .font = ui->font,
        .size = UI_FONT_SIZE,
        .color = UI_COLOR_TEXT,
        .scale = ui->scale,
    };
    return style;
}

static f32 uiFieldLineHeight(UiContext* ui)
{
    f32 height = 0.0f;
    if (ui->text)
    {
        TextStyle style = uiFieldStyle(ui);
        TextBox box = {0};
        height = txtDraw(ui->text, 0, uiClip(ui), Str8Lit(" "), &style, box).y;
    }
    if (height <= 0.0f)
    {
        height = UI_FONT_SIZE * ui->scale;
    }
    return height;
}

// NOTE: Pixels from the start of the line at lineStart to the caret before character at. A password is one star per
// character.
static f32 uiFieldCaretX(UiContext* ui, u32 lineStart, u32 at, b32 password)
{
    if (!ui->text)
    {
        return 0.0f;
    }
    TextStyle style = uiFieldStyle(ui);
    if (password)
    {
        u32 star = '*';
        return (f32)(at - lineStart) * txtWidth(ui->text, &star, 1, &style);
    }
    return txtWidth(ui->text, ui->field.chars + lineStart, at - lineStart, &style);
}

// NOTE: The caret position on the line at lineStart nearest x. Caret x grows with the index, so a binary search keeps
// x(lo) <= x < x(hi) until they are neighbours, then takes the nearer one.
static u32 uiFieldHitLine(UiContext* ui, u32 lineStart, f32 x, b32 password)
{
    u32 lo = lineStart;
    u32 hi = uiFieldLineEnd(&ui->field, lineStart);
    if (uiFieldCaretX(ui, lineStart, hi, password) <= x)
    {
        return hi;
    }
    while (hi - lo > 1)
    {
        u32 mid = lo + (hi - lo) / 2;
        if (uiFieldCaretX(ui, lineStart, mid, password) <= x)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    f32 left = x - uiFieldCaretX(ui, lineStart, lo, password);
    f32 right = uiFieldCaretX(ui, lineStart, hi, password) - x;
    return left <= right ? lo : hi;
}

// NOTE: The caret position under a point given from the text's top-left.
static u32 uiFieldHit(UiContext* ui, f32 x, f32 y, f32 lineHeight, b32 password)
{
    UiFocusedField* field = &ui->field;
    u32 lineStart = 0;
    while (y >= lineHeight)
    {
        u32 lineEnd = uiFieldLineEnd(field, lineStart);
        if (lineEnd == field->charCount)
        {
            break;
        }
        lineStart = lineEnd + 1;
        y -= lineHeight;
    }
    return uiFieldHitLine(ui, lineStart, x, password);
}

// NOTE: The caret position on the line above (up) or below the caret, nearest the caret's x; the text's start or end
// when there is no such line.
static u32 uiFieldLineAboveOrBelow(UiContext* ui, b32 up)
{
    UiFocusedField* field = &ui->field;
    u32 lineStart = uiFieldLineStart(field, field->caret);
    f32 x = uiFieldCaretX(ui, lineStart, field->caret, 0);
    if (up)
    {
        if (lineStart == 0)
        {
            return 0;
        }
        return uiFieldHitLine(ui, uiFieldLineStart(field, lineStart - 1), x, 0);
    }
    u32 lineEnd = uiFieldLineEnd(field, field->caret);
    if (lineEnd == field->charCount)
    {
        return field->charCount;
    }
    return uiFieldHitLine(ui, lineEnd + 1, x, 0);
}

static u32 uiKeyPresses(UiContext* ui, Key key)
{
    return ui->input->keys[key].pressCount;
}

// NOTE: The focused field's keyboard: typing, shortcuts, editing and caret keys. Returns 1 when the text changed.
static b32 uiFieldHandleKeys(UiContext* ui, uptr capacity, b32 multiline, b32 password)
{
    UiFocusedField* field = &ui->field;
    SysInput* input = ui->input;
    b32 shift = input->keys[Key_Shift].down;
    b32 ctrl = uiCtrlDown(input);
    b32 edited = 0;
    if (uiKeyPresses(ui, Key_Escape))
    {
        field->id = 0;
        return 0;
    }
    if (input->textSize > 0)
    {
        Str8 typed =
        {
            .data = input->text,
            .size = input->textSize,
        };
        edited |= uiFieldInsert(field, typed, capacity, multiline);
    }
    if (ctrl && uiKeyPresses(ui, Key_A))
    {
        field->anchor = 0;
        field->caret = field->charCount;
    }
    b32 hasSelection = field->caret != field->anchor;
    b32 cut = ctrl && uiKeyPresses(ui, Key_X);
    b32 copy = ctrl && uiKeyPresses(ui, Key_C);
    if ((copy || cut) && hasSelection && !password)
    {
        uiFieldCopy(ui);
        if (cut)
        {
            edited |= uiFieldDeleteSelection(field);
        }
    }
    if (ctrl && uiKeyPresses(ui, Key_V))
    {
        Str8 clipboard =
        {
            .data = ui->clipboard,
            .size = ui->clipboardSize,
        };
        edited |= uiFieldInsert(field, clipboard, capacity, multiline);
    }
    if (multiline)
    {
        for (u32 i = 0; i < uiKeyPresses(ui, Key_Enter); i += 1)
        {
            edited |= uiFieldInsert(field, Str8Lit("\n"), capacity, multiline);
        }
    }
    for (u32 i = 0; i < uiKeyPresses(ui, Key_Backspace); i += 1)
    {
        // NOTE: Without a selection, select the character before the caret, then delete the selection.
        if (field->caret == field->anchor && field->caret > 0)
        {
            field->anchor = field->caret - 1;
        }
        edited |= uiFieldDeleteSelection(field);
    }
    for (u32 i = 0; i < uiKeyPresses(ui, Key_Delete); i += 1)
    {
        if (field->caret == field->anchor && field->caret < field->charCount)
        {
            field->anchor = field->caret + 1;
        }
        edited |= uiFieldDeleteSelection(field);
    }

    for (u32 i = 0; i < uiKeyPresses(ui, Key_Left); i += 1)
    {
        // NOTE: Without shift, a selection collapses to its end on that side first.
        if (!shift && field->caret != field->anchor)
        {
            uiFieldMoveCaret(field, uiFieldSelectionStart(field), 0);
        }
        else if (field->caret > 0)
        {
            uiFieldMoveCaret(field, field->caret - 1, shift);
        }
    }
    for (u32 i = 0; i < uiKeyPresses(ui, Key_Right); i += 1)
    {
        if (!shift && field->caret != field->anchor)
        {
            uiFieldMoveCaret(field, uiFieldSelectionEnd(field), 0);
        }
        else if (field->caret < field->charCount)
        {
            uiFieldMoveCaret(field, field->caret + 1, shift);
        }
    }
    if (uiKeyPresses(ui, Key_Home))
    {
        uiFieldMoveCaret(field, uiFieldLineStart(field, field->caret), shift);
    }
    if (uiKeyPresses(ui, Key_End))
    {
        uiFieldMoveCaret(field, uiFieldLineEnd(field, field->caret), shift);
    }
    if (multiline)
    {
        for (u32 i = 0; i < uiKeyPresses(ui, Key_Up); i += 1)
        {
            uiFieldMoveCaret(field, uiFieldLineAboveOrBelow(ui, 1), shift);
        }
        for (u32 i = 0; i < uiKeyPresses(ui, Key_Down); i += 1)
        {
            uiFieldMoveCaret(field, uiFieldLineAboveOrBelow(ui, 0), shift);
        }
    }
    return edited;
}

b32 uiTextField(UiContext* ui, Str8 label, UiTextBuffer* text, u32 flags, f32 width, f32 height)
{
    b32 multiline = (flags & UiTextFlag_Multiline) != 0;
    b32 password = (flags & UiTextFlag_Password) != 0;
    Assert(!(multiline && password));
    // NOTE: So the focused field's characters always fit ui->field.chars.
    Assert(text->capacity <= UI_MAX_FIELD_CHARS);
    UiFocusedField* field = &ui->field;
    u32 id = uiMakeId(ui, label);
    f32 h = UI_WIDGET_HEIGHT * ui->scale;
    if (height > 0.0f)
    {
        h = height * ui->scale;
    }
    UiRect r = uiLayoutNext(ui, width * ui->scale, h);
    f32 pad = UI_SPACING * ui->scale;
    f32 lineHeight = uiFieldLineHeight(ui);
    // NOTE: The view is where text shows: inside the paddings, and for one line the whole height, centred.
    UiRect view = uiMakeRect(r.x + pad, r.y, fMax(r.w - 2.0f * pad, 0.0f), r.h);
    f32 top = r.y + fFloor((r.h - lineHeight) * 0.5f);
    if (multiline)
    {
        view.y += pad;
        view.h = fMax(r.h - 2.0f * pad, 0.0f);
        top = view.y;
    }
    SysInput* input = ui->input;
    b32 hovered = uiHovered(ui, id, r);
    u32 oldFocus = field->id;
    u32 oldCaret = field->caret;
    u32 oldAnchor = field->anchor;

    // NOTE: A press on the field focuses it; a press anywhere else unfocuses it.
    b32 shift = input->keys[Key_Shift].down;
    if (hovered && uiPressed(ui) && !ui->active)
    {
        uiSetActive(ui, id);
        if (field->id != id)
        {
            field->id = id;
            field->caret = 0;
            field->anchor = 0;
            field->scroll = MakeVector2(0.0f, 0.0f);
            shift = 0;
        }
    }
    else if (field->id == id && uiPressed(ui) && !hovered)
    {
        field->id = 0;
    }

    b32 edited = 0;
    if (field->id == id)
    {
        field->seen = 1;
        // NOTE: Every frame, since the caller may have changed the text.
        uiFieldLoad(field, text);
        if (ui->active == id)
        {
            // NOTE: The press puts the caret under the mouse and, without shift, the anchor too; dragging moves only the
            // caret, which selects.
            f32 x = input->mouse.x - view.x + field->scroll.x;
            f32 y = input->mouse.y - top + field->scroll.y;
            field->caret = uiFieldHit(ui, x, y, lineHeight, password);
            if (uiPressed(ui) && !shift)
            {
                field->anchor = field->caret;
            }
        }
        edited = uiFieldHandleKeys(ui, text->capacity, multiline, password);
        if (edited)
        {
            uiFieldStore(field, text);
        }
    }

    Str8 s =
    {
        .data = text->data,
        .size = text->size,
    };
    b32 focused = field->id == id;
    f32 caretW = fMax(fFloor(ui->scale), 1.0f);
    f32 caretX = 0.0f;
    f32 caretY = 0.0f;
    Vector2 scroll = {0};
    if (focused)
    {
        // NOTE: Scroll just enough to keep the caret in view.
        u32 lineStart = uiFieldLineStart(field, field->caret);
        caretX = uiFieldCaretX(ui, lineStart, field->caret, password);
        for (u32 i = 0; i < lineStart; i += 1)
        {
            if (field->chars[i] == '\n')
            {
                caretY += lineHeight;
            }
        }
        scroll = field->scroll;
        if (caretX < scroll.x)
        {
            scroll.x = caretX;
        }
        if (caretX + caretW > scroll.x + view.w)
        {
            scroll.x = caretX + caretW - view.w;
        }
        if (caretY < scroll.y)
        {
            scroll.y = caretY;
        }
        if (caretY + lineHeight > scroll.y + view.h)
        {
            scroll.y = caretY + lineHeight - view.h;
        }
        scroll.x = fMax(scroll.x, 0.0f);
        scroll.y = fMax(scroll.y, 0.0f);
        if (!multiline)
        {
            scroll.y = 0.0f;
        }
        field->scroll = scroll;
    }

    b32 hot = uiIsHot(ui, id, hovered);
    u32 frameColor = UI_COLOR_WIDGET;
    if (hot)
    {
        frameColor = UI_COLOR_HOT;
    }
    if (focused)
    {
        frameColor = UI_COLOR_ACTIVE;
    }
    // NOTE: A border one caret wide in the frame colour, the field's background inside it.
    f32 border = caretW;
    UiRect inside = uiMakeRect(r.x + border, r.y + border, r.w - 2.0f * border, r.h - 2.0f * border);
    uiDrawRect(ui, r, frameColor);
    uiDrawRect(ui, inside, UI_COLOR_FIELD);

    f32 originX = view.x - scroll.x;
    f32 originY = top - scroll.y;
    uiPushClip(ui, view);
    if (focused && field->caret != field->anchor)
    {
        // NOTE: One rect per line the selection touches.
        u32 start = uiFieldSelectionStart(field);
        u32 end = uiFieldSelectionEnd(field);
        u32 lineStart = 0;
        f32 y = originY;
        for (;;)
        {
            u32 lineEnd = uiFieldLineEnd(field, lineStart);
            if (start <= lineEnd && end >= lineStart)
            {
                u32 from = start > lineStart ? start : lineStart;
                u32 to = end < lineEnd ? end : lineEnd;
                f32 x0 = uiFieldCaretX(ui, lineStart, from, password);
                f32 x1 = uiFieldCaretX(ui, lineStart, to, password);
                uiDrawRect(ui, uiMakeRect(originX + x0, y, x1 - x0, lineHeight), UI_COLOR_SELECTION);
            }
            if (lineEnd >= end || lineEnd >= field->charCount)
            {
                break;
            }
            lineStart = lineEnd + 1;
            y += lineHeight;
        }
    }
    u32 starCount = 0;
    if (password)
    {
        starCount = uiCountChars(s);
    }
    if (ui->text)
    {
        TextStyle style = uiFieldStyle(ui);
        TextBox box =
        {
            .x = originX,
            .y = originY,
            .w = view.w,
            .h = view.h,
        };
        if (password)
        {
            // NOTE: Stars in chunks from a fixed string, so a long secret needs no buffer.
            Str8 stars = Str8Lit("****************************************************************");
            u32 star = '*';
            f32 starW = txtWidth(ui->text, &star, 1, &style);
            u32 left = starCount;
            while (left > 0)
            {
                Str8 chunk = stars;
                if (chunk.size > left)
                {
                    chunk.size = left;
                }
                txtDraw(ui->text, ui->list, uiClip(ui), chunk, &style, box);
                box.x += (f32)chunk.size * starW;
                left -= (u32)chunk.size;
            }
        }
        else
        {
            txtDraw(ui->text, ui->list, uiClip(ui), s, &style, box);
        }
    }
    if (focused)
    {
        uiDrawRect(ui, uiMakeRect(fFloor(originX + caretX), originY + caretY, caretW, lineHeight), UI_COLOR_TEXT);
    }
    uiPopClip(ui);

    u32 widgetFlags = 0;
    if (hot)
    {
        widgetFlags |= UiWidgetFlag_Hot;
    }
    if (focused)
    {
        widgetFlags |= UiWidgetFlag_Focused;
    }
    UiWidget* widget = uiAddFrameWidget(ui, id, UiWidgetType_TextField, label, r, widgetFlags, 0.0f);
    if (widget)
    {
        // NOTE: Only the frame's widget list uses the string buffer, so a full buffer empties the dump's text, not the
        // field.
        if (password)
        {
            widget->text = uiPushFrameStars(ui, starCount);
        }
        else
        {
            widget->text = uiPushFrameString(ui, s);
        }
    }
    if (edited || field->id != oldFocus || field->caret != oldCaret || field->anchor != oldAnchor)
    {
        ui->changed = 1;
    }
    return edited;
}
