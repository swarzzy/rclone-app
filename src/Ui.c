#define MM_SCOPE_NAME "UI"

#include "UiInternal.h"

#include <string.h>

// NOTE: Sizes in 96-DPI units; uiBegin scales them.
#define UI_PADDING 12.0f
#define UI_WIDGET_HEIGHT 28.0f
#define UI_SLIDER_HEIGHT 20.0f
#define UI_PROGRESS_BAR_HEIGHT 8.0f
#define UI_SLIDER_HANDLE 12.0f
#define UI_SCROLLBAR_WIDTH 10.0f
#define UI_SCROLLBAR_MIN_THUMB 16.0f
#define UI_WHEEL_STEP 40.0f
#define UI_FONT_SIZE 14.0f
#define UI_CHECKBOX_SIZE 16.0f
#define UI_NO_ICON_SIZE 16.0f // NOTE: The placeholder for an icon without a size.
#define UI_WINDOW_ICON_SIZE 10.0f
#define UI_BOX_RADIUS 4.0f

#define UI_COLOR_WIDGET DrawColor(60, 62, 70, 255)
#define UI_COLOR_HOT DrawColor(78, 82, 94, 255)
#define UI_COLOR_ACTIVE DrawColor(48, 110, 200, 255)
#define UI_COLOR_TRACK DrawColor(44, 45, 50, 255)
#define UI_COLOR_SLIDER_TRACK DrawColor(24, 25, 28, 255)
#define UI_COLOR_FILL DrawColor(48, 110, 200, 255)
#define UI_COLOR_HANDLE DrawColor(210, 212, 218, 255)
#define UI_COLOR_HANDLE_HOT DrawColor(240, 242, 248, 255)
#define UI_COLOR_TEXT DrawColor(225, 227, 232, 255)
#define UI_COLOR_BORDER_HOT DrawColor(140, 146, 164, 255)
#define UI_COLOR_POPUP DrawColor(36, 37, 42, 255)
#define UI_COLOR_MODAL_BACKDROP DrawColor(0, 0, 0, 160)
#define UI_COLOR_NO_ICON DrawColor(120, 90, 160, 255)
#define UI_COLOR_BORDER DrawColor(96, 100, 114, 255)
#define UI_COLOR_FIELD DrawColor(30, 31, 35, 255)
#define UI_COLOR_SELECTION DrawColor(48, 90, 160, 255)

// NOTE: A number as a one-character string, to hash it.
static Str32 uiCharOf(u32* value)
{
    Str32 result =
    {
        .data = value,
        .size = 1,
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
    mmStackGetMarkNamed(stack, "UI context");
    UiContext* ui = mmStackPush(stack, sizeof(UiContext));
    if (ui)
    {
        memset(ui, 0, sizeof(UiContext));
        ui->text = text;
        ui->font = font;
    }
    return ui;
}

u32 uiHash(Str32 data, u32 seed)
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

static u32 uiParentId(UiContext* ui)
{
    if (ui->idCount == 0)
    {
        return 0;
    }
    return ui->ids[ui->idCount - 1];
}

static u32 uiMakeId(UiContext* ui, Str32 label)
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
    u32 id = uiHash(uiCharOf(&index), uiParentId(ui));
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

// NOTE: Adds the widget to this frame's widget list (UiFrameWidgets): its id, type, rect and state as drawn, which the
// test channel hit-tests and dumps. Returns the entry, 0 when the list is full.
static UiWidget* uiAddFrameWidget(UiContext* ui, u32 id, UiWidgetType type, Str32 label, UiRect rect, u32 flags, f32 value)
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
    widget->label = uidbgPushFrameString(ui, label);
    widget->text.data = 0;
    widget->text.size = 0;
    return widget;
}

// Drawing. Everything goes through these, so the clip and texture state is set in one place.

static void uiDrawRect(UiContext* ui, UiRect r, u32 color)
{
    rListSetState(ui->list, uiClip(ui), RENDER_WHITE_TEXTURE, DrawShader_Textured);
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

// NOTE: A sprite that isn't loaded gets a placeholder square.
static void uiDrawSprite(UiContext* ui, UiSprite sprite, UiRect r, u32 color)
{
    const Sprite* loadedSprite = uiGetSprite(sprite);
    if (loadedSprite->texture == RENDER_WHITE_TEXTURE)
    {
        uiDrawRect(ui, r, UI_COLOR_NO_ICON);
        return;
    }
    rListPushSprite(ui->list, uiClip(ui), loadedSprite, r.x, r.y, r.w, r.h, color);
}

static void uiDrawRoundedRect(UiContext* ui, UiRect r, f32 radius, u32 color)
{
    if (r.w <= 0.0f || r.h <= 0.0f)
    {
        return;
    }
    Sprite circle = *uiGetSprite(UiSprite_Circle);
    circle.cornerSize = fMin(radius, 0.5f * fMin(r.w, r.h));
    if (circle.cornerSize <= 0.0f || circle.texture == RENDER_WHITE_TEXTURE)
    {
        uiDrawRect(ui, r, color);
        return;
    }
    rListPushSprite(ui->list, uiClip(ui), &circle, r.x, r.y, r.w, r.h, color);
}

void uiDrawBox(UiContext* ui, UiRect rect, const UiBoxStyle* style)
{
    f32 x0 = fFloor(rect.x + 0.5f);
    f32 y0 = fFloor(rect.y + 0.5f);
    f32 x1 = fFloor(rect.x + rect.w + 0.5f);
    f32 y1 = fFloor(rect.y + rect.h + 0.5f);
    UiRect box = uiMakeRect(x0, y0, x1 - x0, y1 - y0);
    f32 radius = style->radius * ui->scale;
    if (style->border)
    {
        // NOTE: The fill goes over it, one pixel in. The smaller radius keeps the corners' arcs one pixel apart.
        uiDrawRoundedRect(ui, box, radius, style->border);
        box = uiMakeRect(box.x + 1.0f, box.y + 1.0f, box.w - 2.0f, box.h - 2.0f);
        radius -= 1.0f;
    }
    uiDrawRoundedRect(ui, box, radius, style->fill);
}

// NOTE: A widget's box, with the corners all widgets have. border 0 draws none.
static void uiDrawWidgetBox(UiContext* ui, UiRect rect, u32 fill, u32 border)
{
    UiBoxStyle style =
    {
        .fill = fill,
        .border = border,
        .radius = UI_BOX_RADIUS,
    };
    uiDrawBox(ui, rect, &style);
}

// NOTE: Draws the icon at its size, centered vertically in r, and returns its width.
static f32 uiDrawIcon(UiContext* ui, UiIcon icon, f32 x, UiRect r)
{
    f32 size = (icon.size > 0.0f ? icon.size : UI_NO_ICON_SIZE) * ui->scale;
    f32 y = fFloor(r.y + (r.h - size) * 0.5f);
    uiDrawSprite(ui, icon.sprite, uiMakeRect(fFloor(x), y, size, size), icon.color);
    return size;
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
static void uiDrawLabel(UiContext* ui, Str32 label, f32 x, f32 maxX, UiRect r)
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
    UiRect rect = uiMakeRect(parent->x, parent->y, width, parent->rect.y + parent->rect.h - parent->y);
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

static void uiBeginFrame(UiContext* ui, SysInput* input, DrawList* list)
{
    b32 isModalFrame = ui->modalInput != 0;
    if (ui->wasModalFrame != isModalFrame)
    {
        ui->active = 0;
        ui->field.id = 0;
        ui->popup.owner = 0;
        ui->wheelTarget = 0;
    }
    ui->wasModalFrame = isModalFrame;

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
    ui->current->stringCount = 0;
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

void uiBegin(UiContext* ui, SysInput* input, DrawList* list)
{
    ui->modalInput = 0;
    uiBeginFrame(ui, input, list);
}

void uiBeginModalFrame(UiContext* ui, SysInput* input, DrawList* list)
{
    ui->modalInput = input;
    ui->backgroundInput.windowWidth = input->windowWidth;
    ui->backgroundInput.windowHeight = input->windowHeight;
    ui->backgroundInput.dpiScale = input->dpiScale;
    ui->backgroundInput.mouse.x = -1.0f;
    ui->backgroundInput.mouse.y = -1.0f;
    uiBeginFrame(ui, &ui->backgroundInput, list);
}

static void uiDrawPopup(UiContext* ui)
{
    UiPopup* popup = &ui->popup;
    f32 itemHeight = UI_WIDGET_HEIGHT * ui->scale;
    f32 pad = UI_SPACING * ui->scale;
    // NOTE: On top of everything and outside any scrollview's clip.
    ui->clipCount = 1;
    uiDrawWidgetBox(ui, popup->rect, UI_COLOR_POPUP, UI_COLOR_BORDER);
    for (u32 i = 0; i < popup->itemCount; i += 1)
    {
        UiRect r = uiMakeRect(popup->rect.x, popup->rect.y + (f32)i * itemHeight, popup->rect.w, itemHeight);
        // NOTE: One pixel in, so the list's border stays visible.
        UiRect highlight = uiMakeRect(r.x + 1.0f, r.y + 1.0f, r.w - 2.0f, r.h - 2.0f);
        if ((i32)i == popup->hovered)
        {
            uiDrawWidgetBox(ui, highlight, UI_COLOR_HOT, 0);
        }
        else if (i == popup->selected)
        {
            uiDrawWidgetBox(ui, highlight, UI_COLOR_WIDGET, 0);
        }
        f32 x = r.x + pad;
        if (popup->items[i].icon.size > 0.0f)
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
    // NOTE: Glyphs that didn't fit the atlas were skipped; the atlas grows next frame, so draw one more.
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
    SysInput* input = ui->modalInput ? ui->modalInput : ui->input;
    if (ui->active && (!ui->activeSeen || !input->mouseButtons[MouseButton_Left].down))
    {
        ui->active = 0;
        ui->changed = 1;
    }
    if (ui->wheelTarget != ui->wheelTargetNext)
    {
        ui->wheelTarget = ui->wheelTargetNext;
    }
    ui->modalInput = 0;

    UiFrameWidgets* finished = ui->current;
    ui->current = ui->last;
    ui->last = finished;
    ui->frame += 1;
    return ui->changed;
}

// Widgets.

// NOTE: icon is 0 for a button without one; an icon that failed to load still gets its placeholder square.
static b32 uiButtonWithIcon(UiContext* ui, Str32 label, const UiIcon* icon, f32 width, b32 isEnabled)
{
    u32 id = uiMakeId(ui, label);
    UiRect r = uiLayoutNext(ui, width * ui->scale, UI_WIDGET_HEIGHT * ui->scale);
    b32 hovered = isEnabled && uiHovered(ui, id, r);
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
    u32 color = isEnabled ? uiWidgetColor(ui, id, hot) : UI_COLOR_TRACK;
    uiDrawWidgetBox(ui, r, color, 0);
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

b32 uiButton(UiContext* ui, Str32 label, f32 width)
{
    return uiButtonWithIcon(ui, label, 0, width, 1);
}

void uiDisabledButton(UiContext* ui, Str32 label, f32 width)
{
    uiButtonWithIcon(ui, label, 0, width, 0);
}

b32 uiIconButton(UiContext* ui, Str32 label, UiIcon icon, f32 width)
{
    return uiButtonWithIcon(ui, label, &icon, width, 1);
}

void uiIcon(UiContext* ui, Str32 label, UiIcon icon)
{
    u32 id = uiMakeId(ui, label);
    f32 size = (icon.size > 0.0f ? icon.size : UI_NO_ICON_SIZE) * ui->scale;
    UiRect r = uiLayoutNext(ui, size, size);
    uiDrawIcon(ui, icon, r.x, r);
    u32 flags = uiHovered(ui, id, r) ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Icon, label, r, flags, (f32)icon.sprite);
}

b32 uiSlider(UiContext* ui, Str32 label, f32* value, f32 min, f32 max, f32 width)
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
    uiDrawWidgetBox(ui, track, UI_COLOR_SLIDER_TRACK, 0);
    uiDrawWidgetBox(ui, fill, UI_COLOR_FILL, 0);
    uiDrawWidgetBox(ui, handle, handleColor, 0);
    u32 flags = hot ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Slider, label, r, flags, *value);
    return changed;
}

b32 uiDropdown(UiContext* ui, Str32 label, const UiItem* items, u32 itemCount, u32* selected, f32 width)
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
        popup->labelCharCount = 0;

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
            u32 itemId = uiHash(uiCharOf(&i), id);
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
            uiAddFrameWidget(ui, itemId, UiWidgetType_DropdownItem, items[i].label, itemRect, itemFlags, (f32)i);
            // NOTE: The popup keeps its own copy of the label for uiEnd; a label that doesn't fit is drawn empty.
            Str32 itemLabel = items[i].label;
            Str32 copy = {0};
            if (itemLabel.size <= UI_MAX_POPUP_LABEL_CHARS - popup->labelCharCount)
            {
                copy.data = popup->labelChars + popup->labelCharCount;
                copy.size = itemLabel.size;
                memcpy(copy.data, itemLabel.data, itemLabel.size * sizeof(u32));
                popup->labelCharCount += itemLabel.size;
            }
            popup->items[i].label = copy;
            popup->items[i].icon = items[i].icon;
        }
        ui->clipCount = savedClipCount;
        ui->container = savedContainer;
        uiPopId(ui);

        // NOTE: A press anywhere else, or Escape, closes the list without picking.
        b32 pressOutside = uiPressed(ui) && !ui->active && !uiRectContains(popup->rect, mouse);
        if (pressOutside || sysGetKeyPressCount(ui->input, Key_Escape))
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
    uiDrawWidgetBox(ui, r, color, UI_COLOR_BORDER);
    f32 pad = UI_SPACING * ui->scale;
    f32 arrow = 8.0f * ui->scale;
    f32 x = r.x + pad;
    if (*selected < itemCount)
    {
        if (items[*selected].icon.size > 0.0f)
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

void uiText(UiContext* ui, Str32 text, const TextStyle* style, f32 width, f32 height)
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

void uiBeginScroll(UiContext* ui, Str32 label, UiScroll* scroll, f32 width, f32 height, f32 padding)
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

    u32 barId = uiHash(Str32Lit("#scrollbar"), id);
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
        u32 thumbColor = uiWidgetColor(ui, barId, hot);
        uiDrawWidgetBox(ui, thumb, thumbColor, 0);
    }
    uiAddFrameWidget(ui, id, UiWidgetType_Scroll, label, r, 0, scroll->offset);
    uiPushRawId(ui, id);
    u32 container = ui->container;
    ui->container = id;
    u32 barFlags = barHovered ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, barId, UiWidgetType_Scrollbar, Str32Lit("#scrollbar"), bar, barFlags, scroll->offset);

    f32 pad = padding * ui->scale;
    f32 contentTop = r.y + pad - fFloor(scroll->offset);
    UiScrollFrame frame =
    {
        .id = id,
        .scroll = scroll,
        .rect = r,
        .contentTop = contentTop,
        .padding = pad,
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
    f32 widgetsHeight = fMax(layout.y - frame.contentTop - UI_SPACING * ui->scale, 0.0f);
    f32 contentHeight = widgetsHeight + 2.0f * frame.padding;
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

UiList uiBeginList(UiContext* ui, u32 rowCount, f32 rowHeight)
{
    Assert(ui->scrollCount > 0 && !uiLayout(ui)->row);
    UiLayout* layout = uiLayout(ui);
    // NOTE: The clip is the scrollview's content cut by every view around it.
    DrawRect view = uiClip(ui);
    // NOTE: A row advances the layout by its floored height plus the spacing, as uiLayoutNext does.
    UiList list =
    {
        .rowCount = rowCount,
        .top = layout->y,
        .rowStep = fFloor(rowHeight * ui->scale) + UI_SPACING * ui->scale,
    };
    f32 above = fMax((f32)view.y0 - list.top, 0.0f);
    f32 bottom = fMax((f32)view.y1 - list.top, 0.0f);
    // NOTE: Clamped as u32: past 2^24 rows the f32 of rowCount can round up.
    list.end = (u32)fMin(fCeil(bottom / list.rowStep), (f32)rowCount);
    list.end = list.end < rowCount ? list.end : rowCount;
    list.first = (u32)fMin(fFloor(above / list.rowStep), (f32)list.end);
    list.first = list.first < list.end ? list.first : list.end;
    layout->y = list.top + (f32)list.first * list.rowStep;
    return list;
}

void uiEndList(UiContext* ui, UiList list)
{
    uiLayout(ui)->y = list.top + (f32)list.rowCount * list.rowStep;
}

// NOTE: Its own id goes on the ID stack, so the widgets inside may reuse its label.
b32 uiBeginItem(UiContext* ui, Str32 label, f32 height, b32 isSelected)
{
    u32 id = uiMakeId(ui, label);
    UiRect r = uiLayoutNext(ui, 0.0f, height * ui->scale);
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
    if (isSelected)
    {
        uiDrawRect(ui, r, UI_COLOR_SELECTION);
    }
    else if (hot || ui->active == id)
    {
        uiDrawRect(ui, r, uiWidgetColor(ui, id, hot));
    }
    u32 flags = hot ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Item, label, r, flags, isSelected ? 1.0f : 0.0f);
    uiPushRawId(ui, id);
    uiPushLayout(ui, r, 1);
    uiLayout(ui)->savedContainer = ui->container;
    ui->container = id;
    return clicked;
}

void uiEndItem(UiContext* ui)
{
    Assert(ui->layoutCount > 1 && uiLayout(ui)->row);
    ui->container = uiLayout(ui)->savedContainer;
    // NOTE: uiBeginItem already moved the parent layout past the item.
    ui->layoutCount -= 1;
    uiPopId(ui);
}


static b32 uiClickRect(UiContext* ui, u32 id, b32 hovered)
{
    if (hovered && uiPressed(ui) && !ui->active)
    {
        uiSetActive(ui, id);
    }
    b32 clicked = ui->active == id && uiReleased(ui) && hovered;
    ui->changed |= clicked;
    return clicked;
}

static Vector2 uiDragRect(UiContext* ui, u32 id, UiRect rect)
{
    Vector2 mouse = ui->input->mouse;
    Vector2 delta = {0};
    if (uiHovered(ui, id, rect) && uiPressed(ui) && !ui->active)
    {
        ui->dragOffset = mouse;
        uiSetActive(ui, id);
    }
    if (ui->active == id)
    {
        delta.x = mouse.x - ui->dragOffset.x;
        delta.y = mouse.y - ui->dragOffset.y;
        ui->dragOffset = mouse;
        ui->changed |= delta.x != 0.0f || delta.y != 0.0f;
    }
    return delta;
}

static void uiOpenRegion(UiContext* ui, UiRect rect, f32 padding)
{
    uiPushClip(ui, rect);
    f32 pad = padding * ui->scale;
    UiRect inner = uiMakeRect(rect.x + pad, rect.y + pad, fMax(rect.w - 2.0f * pad, 0.0f),
        fMax(rect.h - 2.0f * pad, 0.0f));
    uiPushLayout(ui, inner, 0);
}

UiRect uiReserveLayoutRect(UiContext* ui, f32 width, f32 height)
{
    UiLayout* layout = uiLayout(ui);
    f32 availableWidth = fMax(uiLayoutWidth(ui, 0.0f), 0.0f);
    f32 availableHeight = fMax(layout->rect.y + layout->rect.h - layout->y, 0.0f);
    f32 pixelsWide = width > 0.0f ? fMin(width * ui->scale, availableWidth) : availableWidth;
    f32 pixelsHigh = height > 0.0f ? fMin(height * ui->scale, availableHeight) : availableHeight;
    return uiLayoutNext(ui, pixelsWide, pixelsHigh);
}

f32 uiGetRemainingLayoutWidth(UiContext* ui)
{
    return fMax(uiLayoutWidth(ui, 0.0f), 0.0f) / ui->scale;
}

f32 uiGetRemainingLayoutHeight(UiContext* ui)
{
    UiLayout* layout = uiLayout(ui);
    return fMax(layout->rect.y + layout->rect.h - layout->y, 0.0f) / ui->scale;
}

void uiBeginRegion(UiContext* ui, f32 width, f32 height, f32 padding)
{
    uiOpenRegion(ui, uiReserveLayoutRect(ui, width, height), padding);
}

void uiEndRegion(UiContext* ui)
{
    Assert(ui->layoutCount > 1);
    ui->layoutCount -= 1;
    uiPopClip(ui);
}

// NOTE: Internal dimensions in 96-DPI units. Callers position content using the available layout.
#define UI_WINDOW_TITLE_BAR_HEIGHT 36.0f
#define UI_TAB_BAR_HEIGHT 36.0f
#define UI_WINDOW_MIN_WIDTH 280.0f
#define UI_WINDOW_MIN_HEIGHT 220.0f
#define UI_WINDOW_GRIP_SIZE 14.0f

static UiRect uiWindowRect(UiContext* ui, const UiWindow* window)
{
    f32 width = (f32)ui->input->windowWidth;
    f32 height = (f32)ui->input->windowHeight;
    if (window->maximized)
    {
        return uiMakeRect(0.0f, 0.0f, width, height);
    }
    f32 panelWidth = fMin(fMax(window->width, UI_WINDOW_MIN_WIDTH) * ui->scale, width);
    f32 panelHeight = fMin(fMax(window->height, UI_WINDOW_MIN_HEIGHT) * ui->scale, height);
    f32 x = fClamp(0.0f, window->x * ui->scale, width - panelWidth);
    f32 y = fClamp(0.0f, window->y * ui->scale, height - panelHeight);
    return uiMakeRect(x, y, panelWidth, panelHeight);
}

static b32 uiDrawWindowButton(UiContext* ui, Str32 label, UiRect rect, UiSprite sprite)
{
    u32 id = uiMakeId(ui, label);
    b32 hovered = uiHovered(ui, id, rect);
    b32 clicked = uiClickRect(ui, id, hovered);
    b32 hot = uiIsHot(ui, id, hovered);
    uiDrawRect(ui, rect, uiWidgetColor(ui, id, hot));

    f32 iconSize = fFloor(fMin(UI_WINDOW_ICON_SIZE * ui->scale, fMin(rect.w, rect.h)));
    if (iconSize >= 2.0f)
    {
        f32 iconX = fFloor(rect.x + (rect.w - iconSize) * 0.5f);
        f32 iconY = fFloor(rect.y + (rect.h - iconSize) * 0.5f);
        uiDrawSprite(ui, sprite, uiMakeRect(iconX, iconY, iconSize, iconSize), UI_COLOR_TEXT);
    }

    uiAddFrameWidget(ui, id, UiWidgetType_Button, label, rect, hot ? UiWidgetFlag_Hot : 0, 0.0f);
    return clicked;
}

static UiRect uiDrawPanel(UiContext* ui, u32 id, UiWidgetType type, Str32 title, UiRect rect, f32 value)
{
    uiAddFrameWidget(ui, id, type, title, rect, 0, value);
    uiPushRawId(ui, id);
    ui->container = id;
    uiDrawRect(ui, rect, UI_COLOR_POPUP);
    f32 titleHeight = fMin(UI_WINDOW_TITLE_BAR_HEIGHT * ui->scale, rect.h);
    UiRect bar = uiMakeRect(rect.x, rect.y, rect.w, titleHeight);
    uiDrawRect(ui, bar, UI_COLOR_TRACK);
    return bar;
}

void uiBeginWindow(UiContext* ui, Str32 title, UiWindow* window, b32* shown)
{
    u32 id = uiMakeId(ui, title);
    u32 gripId = uiHash(Str32Lit("Resize"), id);
    u32 dragId = uiHash(Str32Lit("Title bar"), id);
    UiRect rect = uiWindowRect(ui, window);
    f32 buttonSize = UI_WIDGET_HEIGHT * ui->scale;
    f32 titleHeight = fMin(UI_WINDOW_TITLE_BAR_HEIGHT * ui->scale, rect.h);
    f32 gripSize = fMin(UI_WINDOW_GRIP_SIZE * ui->scale, fMin(rect.w, rect.h));

    if (!window->maximized)
    {
        UiRect drag = uiMakeRect(rect.x, rect.y, fMax(rect.w - 2.0f * buttonSize, 0.0f), titleHeight);
        UiRect grip = uiMakeRect(rect.x + rect.w - gripSize, rect.y + rect.h - gripSize, gripSize, gripSize);
        Vector2 move = uiDragRect(ui, dragId, drag);
        Vector2 resize = uiDragRect(ui, gripId, grip);
        if (move.x != 0.0f || move.y != 0.0f)
        {
            window->x = (rect.x + move.x) / ui->scale;
            window->y = (rect.y + move.y) / ui->scale;
        }

        if (resize.x != 0.0f || resize.y != 0.0f)
        {
            f32 maxWidth = ((f32)ui->input->windowWidth - rect.x) / ui->scale;
            f32 maxHeight = ((f32)ui->input->windowHeight - rect.y) / ui->scale;
            window->x = rect.x / ui->scale;
            window->y = rect.y / ui->scale;
            window->width = fClamp(fMin(UI_WINDOW_MIN_WIDTH, maxWidth), (rect.w + resize.x) / ui->scale, maxWidth);
            window->height = fClamp(fMin(UI_WINDOW_MIN_HEIGHT, maxHeight), (rect.h + resize.y) / ui->scale, maxHeight);
        }

        rect = uiWindowRect(ui, window);
    }

    UiRect bar = uiDrawPanel(ui, id, UiWidgetType_Window, title, rect, window->maximized ? 1.0f : 0.0f);
    titleHeight = bar.h;
    buttonSize = fMin(buttonSize, rect.w * 0.5f);
    f32 controls = rect.x + rect.w - 2.0f * buttonSize;
    if (!window->maximized)
    {
        UiRect drag = uiMakeRect(rect.x, rect.y, controls - rect.x, titleHeight);
        uiAddFrameWidget(ui, dragId, UiWidgetType_Button, Str32Lit("Title bar"), drag, 0, 0.0f);
    }
    uiDrawLabel(ui, title, rect.x + UI_PADDING * ui->scale, controls, bar);

    f32 buttonHeight = fMin(buttonSize, titleHeight);
    f32 buttonY = bar.y + (bar.h - buttonHeight) * 0.5f;
    UiRect maximizeButtonRect = uiMakeRect(controls, buttonY, buttonSize, buttonHeight);
    UiRect closeButtonRect = uiMakeRect(controls + buttonSize, buttonY, buttonSize, buttonHeight);

    b32 wasMaximized = window->maximized;
    if (uiDrawWindowButton(ui, Str32Lit("Maximize"), maximizeButtonRect, UiSprite_Maximize))
    {
        window->maximized = !window->maximized;
    }

    if (uiDrawWindowButton(ui, Str32Lit("Close"), closeButtonRect, UiSprite_Close))
    {
        *shown = 0;
    }

    ui->windowGrip = uiMakeRect(rect.x + rect.w - gripSize, rect.y + rect.h - gripSize, 0.0f, 0.0f);
    if (!wasMaximized)
    {
        ui->windowGrip.w = gripSize;
        ui->windowGrip.h = gripSize;
        uiAddFrameWidget(ui, gripId, UiWidgetType_Button, Str32Lit("Resize"), ui->windowGrip, 0, 0.0f);
    }

    f32 bodyHeight = fMax(rect.h - titleHeight - ui->windowGrip.h, 0.0f);
    UiRect body = uiMakeRect(rect.x, rect.y + titleHeight, rect.w, bodyHeight);
    uiOpenRegion(ui, body, 0.0f);
}

void uiEndWindow(UiContext* ui)
{
    uiEndRegion(ui);
    UiRect grip = ui->windowGrip;
    if (grip.w > 0.0f)
    {
        uiDrawRect(ui, grip, UI_COLOR_WIDGET);
        uiDrawLabel(ui, Str32Lit("/"), grip.x + grip.w / 3.0f, grip.x + grip.w, grip);
    }
    ui->container = 0;
    uiPopId(ui);
}

void uiBeginModal(UiContext* ui, Str32 title, f32 width, f32 height)
{
    Assert(ui->input == &ui->backgroundInput && ui->modalInput && ui->layoutCount == 1 && ui->idCount == 0);
    ui->input = ui->modalInput;

    f32 windowWidth = (f32)ui->input->windowWidth;
    f32 windowHeight = (f32)ui->input->windowHeight;
    UiRect backdrop = uiMakeRect(0.0f, 0.0f, windowWidth, windowHeight);
    uiDrawRect(ui, backdrop, UI_COLOR_MODAL_BACKDROP);

    f32 panelWidth = fMin(width * ui->scale, windowWidth);
    f32 panelHeight = fMin(height * ui->scale, windowHeight);
    UiRect panel = uiMakeRect((windowWidth - panelWidth) * 0.5f, (windowHeight - panelHeight) * 0.5f,
        panelWidth, panelHeight);
    u32 id = uiMakeId(ui, title);
    UiRect bar = uiDrawPanel(ui, id, UiWidgetType_Modal, title, panel, 0.0f);
    uiDrawLabel(ui, title, bar.x + UI_PADDING * ui->scale, bar.x + bar.w, bar);

    UiRect body = uiMakeRect(panel.x, panel.y + bar.h, panel.w, panel.h - bar.h);
    uiOpenRegion(ui, body, 0.0f);
}

void uiEndModal(UiContext* ui)
{
    uiEndRegion(ui);
    ui->container = 0;
    uiPopId(ui);
    ui->input = &ui->backgroundInput;
}

void uiTabs(UiContext* ui, const Str32* labels, u32 count, u32* selected)
{
    Assert(count > 0);
    UiRect bar = uiReserveLayoutRect(ui, 0.0f, UI_TAB_BAR_HEIGHT);
    uiPushClip(ui, bar);
    uiPushRawId(ui, uiMakeId(ui, Str32Lit("#tabs")));
    f32 width = bar.w / (f32)count;
    for (u32 index = 0; index < count; index += 1)
    {
        Str32 label = labels[index];
        u32 id = uiMakeId(ui, label);
        UiRect rect = uiMakeRect(bar.x + width * (f32)index, bar.y, width, bar.h);
        b32 hovered = uiHovered(ui, id, rect);
        if (uiClickRect(ui, id, hovered))
        {
            *selected = index;
        }
        b32 hot = uiIsHot(ui, id, hovered);
        uiDrawRect(ui, rect, uiWidgetColor(ui, id, hot));
        b32 current = index == *selected;
        if (current)
        {
            f32 thickness = 3.0f * ui->scale;
            UiRect line = uiMakeRect(rect.x, rect.y + fMax(rect.h - thickness, 0.0f), rect.w, fMin(rect.h, thickness));
            uiDrawRect(ui, line, UI_COLOR_ACTIVE);
        }
        f32 pad = UI_PADDING * ui->scale;
        uiDrawLabel(ui, label, rect.x + pad, rect.x + rect.w - pad, rect);
        uiAddFrameWidget(ui, id, UiWidgetType_Tab, label, rect, hot ? UiWidgetFlag_Hot : 0, current ? 1.0f : 0.0f);
    }
    uiPopId(ui);
    uiPopClip(ui);
}

void uiBeginSplit(UiContext* ui, Str32 label, f32* topPaneFraction)
{
    UiRect area = uiReserveLayoutRect(ui, 0.0f, 0.0f);
    f32 thickness = fMin(8.0f * ui->scale, area.h);
    f32 range = area.h - thickness;
    f32 minimum = fMin(48.0f * ui->scale, range * 0.5f);
    f32 height = fFloor(fClamp(minimum, range * *topPaneFraction, range - minimum));
    UiRect bar = uiMakeRect(area.x, area.y + height, area.w, thickness);
    u32 id = uiMakeId(ui, label);
    Vector2 delta = uiDragRect(ui, id, bar);
    if (range > 0.0f && delta.y != 0.0f)
    {
        f32 position = fClamp(minimum, range * *topPaneFraction + delta.y, range - minimum);
        *topPaneFraction = position / range;
        height = fFloor(position);
        bar.y = area.y + height;
    }
    b32 hot = uiIsHot(ui, id, uiHovered(ui, id, bar));
    uiDrawRect(ui, bar, uiWidgetColor(ui, id, hot));
    f32 handleWidth = fMin(36.0f * ui->scale, bar.w);
    UiRect handle = uiMakeRect(bar.x + (bar.w - handleWidth) * 0.5f, bar.y + thickness * 0.375f,
        handleWidth, thickness * 0.25f);
    uiDrawRect(ui, handle, UI_COLOR_HANDLE);
    uiAddFrameWidget(ui, id, UiWidgetType_Splitter, label, bar, hot ? UiWidgetFlag_Hot : 0, *topPaneFraction);
    ui->splitBottom = uiMakeRect(area.x, bar.y + thickness, area.w, range - height);
    uiOpenRegion(ui, uiMakeRect(area.x, area.y, area.w, height), 0.0f);
}

void uiBeginSplitBottomPane(UiContext* ui)
{
    uiEndRegion(ui);
    uiOpenRegion(ui, ui->splitBottom, 0.0f);
}

b32 uiCheckbox(UiContext* ui, Str32 label, b32* isChecked, f32 width)
{
    u32 id = uiMakeId(ui, label);
    UiRect r = uiLayoutNext(ui, width * ui->scale, UI_WIDGET_HEIGHT * ui->scale);
    b32 hovered = uiHovered(ui, id, r);
    b32 clicked = uiClickRect(ui, id, hovered);
    if (clicked)
    {
        *isChecked = !*isChecked;
    }
    b32 hot = uiIsHot(ui, id, hovered);
    f32 boxSize = fFloor(UI_CHECKBOX_SIZE * ui->scale);
    UiRect box = uiMakeRect(r.x, fFloor(r.y + (r.h - boxSize) * 0.5f), boxSize, boxSize);
    u32 boxColor = uiWidgetColor(ui, id, hot);
    uiDrawWidgetBox(ui, box, boxColor, UI_COLOR_BORDER);
    if (*isChecked)
    {
        f32 inset = fFloor(boxSize * 0.25f);
        UiRect mark = uiMakeRect(box.x + inset, box.y + inset, box.w - 2.0f * inset, box.h - 2.0f * inset);
        UiBoxStyle markStyle =
        {
            .fill = UI_COLOR_FILL,
            .radius = 0.5f * UI_BOX_RADIUS,
        };
        uiDrawBox(ui, mark, &markStyle);
    }
    uiDrawLabel(ui, label, box.x + box.w + UI_SPACING * ui->scale, r.x + r.w, r);
    uiAddFrameWidget(ui, id, UiWidgetType_Checkbox, label, r, hot ? UiWidgetFlag_Hot : 0, *isChecked ? 1.0f : 0.0f);
    return clicked;
}

void uiProgressBar(UiContext* ui, Str32 label, f32 fraction, f32 width)
{
    u32 id = uiMakeId(ui, label);
    UiRect r = uiLayoutNext(ui, width * ui->scale, UI_WIDGET_HEIGHT * ui->scale);
    fraction = fClamp(0.0f, fraction, 1.0f);
    f32 barHeight = fFloor(UI_PROGRESS_BAR_HEIGHT * ui->scale);
    UiRect bar = uiMakeRect(r.x, r.y + fFloor((r.h - barHeight) * 0.5f), r.w, barHeight);
    uiDrawWidgetBox(ui, bar, UI_COLOR_SLIDER_TRACK, 0);
    // NOTE: The whole bar cut at the fraction: a box as narrow as a small fraction would stick out of the rounded end.
    UiRect done = uiMakeRect(bar.x, bar.y, fFloor(bar.w * fraction), bar.h);
    uiPushClip(ui, done);
    uiDrawWidgetBox(ui, bar, UI_COLOR_FILL, 0);
    uiPopClip(ui);
    uiAddFrameWidget(ui, id, UiWidgetType_ProgressBar, label, r, 0, fraction);
}

void uiLabelValue(UiContext* ui, Str32 label, Str32 value)
{
    UiRect rect = uiLayoutNext(ui, 0.0f, UI_TREE_ROW_HEIGHT * ui->scale);
    f32 width = 0.0f;
    if (ui->text)
    {
        TextStyle style =
        {
            .font = ui->font,
            .size = UI_FONT_SIZE,
            .scale = ui->scale,
        };
        width = fCeil(txtWidth(ui->text, value, &style));
    }
    f32 right = rect.x + rect.w;
    f32 valueX = fMax(right - width, rect.x);
    uiDrawLabel(ui, label, rect.x, valueX - UI_SPACING * ui->scale, rect);
    uiDrawLabel(ui, value, valueX, right, rect);
    u32 id = uiMakeId(ui, label);
    UiWidget* widget = uiAddFrameWidget(ui, id, UiWidgetType_Value, label, rect, 0, 0.0f);
    if (widget)
    {
        widget->text = uidbgPushFrameString(ui, value);
    }
}

b32 uiTreeRow(UiContext* ui, Str32 label, Str32 description, u32 depth, b32 selected, b32* expanded)
{
    UiRect rect = uiLayoutNext(ui, 0.0f, UI_TREE_ROW_HEIGHT * ui->scale);
    u32 id = uiMakeId(ui, label);
    f32 inset = (8.0f + 18.0f * (f32)depth) * ui->scale;
    f32 markerWidth = 16.0f * ui->scale;
    f32 right = rect.x + rect.w;
    f32 markerX = rect.x + inset;
    UiRect markerRect = uiMakeRect(markerX, rect.y, fMax(fMin(markerWidth, right - markerX), 0.0f), rect.h);
    b32 hovered = uiHovered(ui, id, rect);
    b32 overMarker = expanded && uiRectContains(markerRect, ui->input->mouse);
    b32 clicked = uiClickRect(ui, id, hovered && !overMarker);
    b32 hot = uiIsHot(ui, id, hovered);
    if (hot || selected || ui->active == id)
    {
        uiDrawRect(ui, rect, selected ? UI_COLOR_SELECTION : uiWidgetColor(ui, id, hot));
    }
    u32 toggleId = uiHash(Str32Lit("Expand"), id);
    b32 toggleHot = 0;
    if (expanded)
    {
        b32 toggleHovered = uiHovered(ui, toggleId, markerRect);
        if (uiClickRect(ui, toggleId, toggleHovered))
        {
            *expanded = !*expanded;
        }
        toggleHot = uiIsHot(ui, toggleId, toggleHovered);
        Str32 marker = *expanded ? Str32Lit("v") : Str32Lit(">");
        uiDrawLabel(ui, marker, markerX, fMin(markerX + markerWidth, right), rect);
    }
    f32 textX = markerX + markerWidth;
    if (ui->text && textX < right)
    {
        TextStyle style =
        {
            .font = ui->font,
            .size = UI_FONT_SIZE,
            .color = UI_COLOR_TEXT,
            .valign = TextVAlign_Center,
            .scale = ui->scale,
        };
        UiRect descriptionRect = uiMakeRect(textX, rect.y, right - textX, rect.h);
        TextBox descriptionBox = uiTextBox(descriptionRect);
        descriptionBox.maxLineCount = 1;
        descriptionBox.shouldTruncateToFit = 1;

        uiPushClip(ui, descriptionRect);
        txtDraw(ui->text, ui->list, uiClip(ui), description, &style, descriptionBox);
        uiPopClip(ui);
    }
    u32 flags = hot ? UiWidgetFlag_Hot : 0;
    if (expanded && *expanded)
    {
        flags |= UiWidgetFlag_Open;
    }
    uiAddFrameWidget(ui, id, UiWidgetType_TreeRow, label, rect, flags, selected ? 1.0f : 0.0f);
    if (expanded)
    {
        u32 parent = ui->container;
        ui->container = id;
        uiAddFrameWidget(ui, toggleId, UiWidgetType_Button, Str32Lit("Expand"), markerRect,
            toggleHot ? UiWidgetFlag_Hot : 0, *expanded ? 1.0f : 0.0f);
        ui->container = parent;
    }
    return clicked;
}

b32 uiRegisterClickableRect(UiContext* ui, Str32 label, UiRect rect, b32* isHot)
{
    u32 id = uiMakeId(ui, label);
    b32 hovered = uiHovered(ui, id, rect);
    b32 clicked = uiClickRect(ui, id, hovered);
    u32 flags = uiIsHot(ui, id, hovered) ? UiWidgetFlag_Hot : 0;
    *isHot = flags != 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Surface, label, rect, flags, 0.0f);
    return clicked;
}

// Text fields. The caller's text is UTF-32 (UiTextBuffer), so every position is a character index and the field edits
// it in place.

static uptr uiFieldSelectionStart(UiFocusedField* field)
{
    return field->caret < field->anchor ? field->caret : field->anchor;
}

static uptr uiFieldSelectionEnd(UiFocusedField* field)
{
    return field->caret > field->anchor ? field->caret : field->anchor;
}

static uptr uiFieldLineStart(UiTextBuffer* text, uptr at)
{
    while (at > 0 && text->data[at - 1] != '\n')
    {
        at -= 1;
    }
    return at;
}

static uptr uiFieldLineEnd(UiTextBuffer* text, uptr at)
{
    while (at < text->size && text->data[at] != '\n')
    {
        at += 1;
    }
    return at;
}

// NOTE: Moves the caret; without shift the selection collapses onto it.
static void uiFieldMoveCaret(UiFocusedField* field, uptr at, b32 shift)
{
    field->caret = at;
    if (!shift)
    {
        field->anchor = at;
    }
}

// NOTE: Returns 1 when there was a selection to delete.
static b32 uiFieldDeleteSelection(UiFocusedField* field, UiTextBuffer* text)
{
    uptr start = uiFieldSelectionStart(field);
    uptr end = uiFieldSelectionEnd(field);
    if (start == end)
    {
        return 0;
    }
    memmove(text->data + start, text->data + end, (text->size - end) * sizeof(u32));
    text->size -= end - start;
    field->caret = start;
    field->anchor = start;
    return 1;
}

static b32 uiFieldKeeps(u32 c, b32 multiline)
{
    if (c == '\n')
    {
        return multiline;
    }
    return c >= 0x20 && c != 0x7F;
}

// NOTE: Replaces the selection with src, minus control characters ('\n' stays in a multiline field) and what doesn't
// fit the capacity. The caret ends after the inserted text. Returns 1 when the text changed.
static b32 uiFieldInsert(UiFocusedField* field, UiTextBuffer* text, Str32 src, b32 multiline)
{
    b32 deleted = uiFieldDeleteSelection(field, text);
    uptr room = text->capacity - text->size;
    uptr count = 0;
    for (uptr i = 0; i < src.size && count < room; i += 1)
    {
        if (uiFieldKeeps(src.data[i], multiline))
        {
            count += 1;
        }
    }
    uptr at = field->caret;
    memmove(text->data + at + count, text->data + at, (text->size - at) * sizeof(u32));
    uptr written = 0;
    for (uptr i = 0; written < count; i += 1)
    {
        if (uiFieldKeeps(src.data[i], multiline))
        {
            text->data[at + written] = src.data[i];
            written += 1;
        }
    }
    text->size += count;
    field->caret = at + count;
    field->anchor = field->caret;
    return deleted || count > 0;
}

void uiSetClipboard(UiContext* ui, Str32 text)
{
    uptr size = text.size;
    if (size > UI_MAX_CLIPBOARD)
    {
        size = UI_MAX_CLIPBOARD;
    }
    if (size > 0)
    {
        memcpy(ui->clipboard, text.data, size * sizeof(u32));
    }
    ui->clipboardSize = size;
}

Str32 uiGetCopiedText(UiContext* ui)
{
    Str32 copied = {0};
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
    return sysGetKeyDown(input, Key_Ctrl) && !sysGetKeyDown(input, Key_Alt);
}

b32 uiWantsPaste(UiContext* ui, SysInput* input)
{
    return ui->field.id && uiCtrlDown(input) && sysGetKeyPressCount(input, Key_V);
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
        height = txtDraw(ui->text, 0, uiClip(ui), Str32Lit(" "), &style, box).y;
    }
    if (height <= 0.0f)
    {
        height = UI_FONT_SIZE * ui->scale;
    }
    return height;
}

static f32 uiFieldStarWidth(UiContext* ui)
{
    TextStyle style = uiFieldStyle(ui);
    u32 star = '*';
    Str32 stars =
    {
        .data = &star,
        .size = 1,
    };
    return txtWidth(ui->text, stars, &style);
}

// NOTE: Pixels from the start of the line at lineStart to the caret before character at. A password is one star per
// character.
static f32 uiFieldCaretX(UiContext* ui, UiTextBuffer* text, uptr lineStart, uptr at, b32 password)
{
    if (!ui->text)
    {
        return 0.0f;
    }
    if (password)
    {
        return (f32)(at - lineStart) * uiFieldStarWidth(ui);
    }
    TextStyle style = uiFieldStyle(ui);
    Str32 before =
    {
        .data = text->data + lineStart,
        .size = at - lineStart,
    };
    return txtWidth(ui->text, before, &style);
}

// NOTE: The caret position on the line at lineStart nearest x. Caret x grows with the index, so a binary search keeps
// x(lo) <= x < x(hi) until they are neighbours, then takes the nearer one.
static uptr uiFieldHitLine(UiContext* ui, UiTextBuffer* text, uptr lineStart, f32 x, b32 password)
{
    uptr lo = lineStart;
    uptr hi = uiFieldLineEnd(text, lineStart);
    if (uiFieldCaretX(ui, text, lineStart, hi, password) <= x)
    {
        return hi;
    }
    while (hi - lo > 1)
    {
        uptr mid = lo + (hi - lo) / 2;
        if (uiFieldCaretX(ui, text, lineStart, mid, password) <= x)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    f32 left = x - uiFieldCaretX(ui, text, lineStart, lo, password);
    f32 right = uiFieldCaretX(ui, text, lineStart, hi, password) - x;
    return left <= right ? lo : hi;
}

// NOTE: The caret position under a point given from the text's top-left.
static uptr uiFieldHit(UiContext* ui, UiTextBuffer* text, f32 x, f32 y, f32 lineHeight, b32 password)
{
    uptr lineStart = 0;
    while (y >= lineHeight)
    {
        uptr lineEnd = uiFieldLineEnd(text, lineStart);
        if (lineEnd == text->size)
        {
            break;
        }
        lineStart = lineEnd + 1;
        y -= lineHeight;
    }
    return uiFieldHitLine(ui, text, lineStart, x, password);
}

// NOTE: The caret position on the line above the caret, nearest the caret's x; the text's start on the first line.
static uptr uiFieldLineAbove(UiContext* ui, UiTextBuffer* text)
{
    uptr caret = ui->field.caret;
    uptr lineStart = uiFieldLineStart(text, caret);
    if (lineStart == 0)
    {
        return 0;
    }
    f32 x = uiFieldCaretX(ui, text, lineStart, caret, 0);
    return uiFieldHitLine(ui, text, uiFieldLineStart(text, lineStart - 1), x, 0);
}

// NOTE: The caret position on the line below the caret, nearest the caret's x; the text's end on the last line.
static uptr uiFieldLineBelow(UiContext* ui, UiTextBuffer* text)
{
    uptr caret = ui->field.caret;
    uptr lineEnd = uiFieldLineEnd(text, caret);
    if (lineEnd == text->size)
    {
        return text->size;
    }
    f32 x = uiFieldCaretX(ui, text, uiFieldLineStart(text, caret), caret, 0);
    return uiFieldHitLine(ui, text, lineEnd + 1, x, 0);
}

// NOTE: The focused field's keyboard: typing, shortcuts, editing and caret keys. Returns 1 when the text changed.
static b32 uiFieldHandleKeys(UiContext* ui, UiTextBuffer* text, b32 multiline, b32 password)
{
    UiFocusedField* field = &ui->field;
    SysInput* input = ui->input;
    b32 shift = sysGetKeyDown(input, Key_Shift);
    b32 ctrl = uiCtrlDown(input);
    b32 edited = 0;
    if (sysGetKeyPressCount(ui->input, Key_Escape))
    {
        field->id = 0;
        return 0;
    }
    Str32 typed =
    {
        .data = input->text,
        .size = input->textSize,
    };
    if (typed.size > 0)
    {
        edited |= uiFieldInsert(field, text, typed, multiline);
    }
    if (ctrl && sysGetKeyPressCount(ui->input, Key_A))
    {
        field->anchor = 0;
        field->caret = text->size;
    }
    uptr selectionSize = uiFieldSelectionEnd(field) - uiFieldSelectionStart(field);
    // NOTE: Nothing is copied or cut that the clipboard can't hold whole, so a cut never loses text.
    b32 canCopy = selectionSize > 0 && selectionSize <= UI_MAX_CLIPBOARD && !password;
    b32 cut = ctrl && sysGetKeyPressCount(ui->input, Key_X);
    b32 copy = ctrl && sysGetKeyPressCount(ui->input, Key_C);
    if ((copy || cut) && canCopy)
    {
        uptr start = uiFieldSelectionStart(field);
        Str32 selection =
        {
            .data = text->data + start,
            .size = uiFieldSelectionEnd(field) - start,
        };
        uiSetClipboard(ui, selection);
        ui->copied = 1;
        if (cut)
        {
            edited |= uiFieldDeleteSelection(field, text);
        }
    }
    if (ctrl && sysGetKeyPressCount(ui->input, Key_V))
    {
        Str32 clipboard =
        {
            .data = ui->clipboard,
            .size = ui->clipboardSize,
        };
        edited |= uiFieldInsert(field, text, clipboard, multiline);
    }
    if (multiline)
    {
        u32 newline = '\n';
        Str32 enter =
        {
            .data = &newline,
            .size = 1,
        };
        for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Enter); i += 1)
        {
            edited |= uiFieldInsert(field, text, enter, multiline);
        }
    }
    for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Backspace); i += 1)
    {
        // NOTE: Without a selection, select the character before the caret, then delete the selection.
        if (field->caret == field->anchor && field->caret > 0)
        {
            field->anchor = field->caret - 1;
        }
        edited |= uiFieldDeleteSelection(field, text);
    }
    for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Delete); i += 1)
    {
        if (field->caret == field->anchor && field->caret < text->size)
        {
            field->anchor = field->caret + 1;
        }
        edited |= uiFieldDeleteSelection(field, text);
    }

    for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Left); i += 1)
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
    for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Right); i += 1)
    {
        if (!shift && field->caret != field->anchor)
        {
            uiFieldMoveCaret(field, uiFieldSelectionEnd(field), 0);
        }
        else if (field->caret < text->size)
        {
            uiFieldMoveCaret(field, field->caret + 1, shift);
        }
    }
    if (sysGetKeyPressCount(ui->input, Key_Home))
    {
        uiFieldMoveCaret(field, uiFieldLineStart(text, field->caret), shift);
    }
    if (sysGetKeyPressCount(ui->input, Key_End))
    {
        uiFieldMoveCaret(field, uiFieldLineEnd(text, field->caret), shift);
    }
    if (multiline)
    {
        for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Up); i += 1)
        {
            uiFieldMoveCaret(field, uiFieldLineAbove(ui, text), shift);
        }
        for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Down); i += 1)
        {
            uiFieldMoveCaret(field, uiFieldLineBelow(ui, text), shift);
        }
    }
    return edited;
}

b32 uiTextField(UiContext* ui, Str32 label, UiTextBuffer* text, u32 flags, f32 width, f32 height)
{
    b32 multiline = (flags & UiTextFlag_Multiline) != 0;
    b32 password = (flags & UiTextFlag_Password) != 0;
    Assert(!(multiline && password));
    Assert(text->size <= text->capacity);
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
    uptr oldCaret = field->caret;
    uptr oldAnchor = field->anchor;

    // NOTE: A press on the field focuses it; a press anywhere else unfocuses it.
    b32 shift = sysGetKeyDown(input, Key_Shift);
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
        // NOTE: The caller may have shortened the text since last frame.
        if (field->caret > text->size)
        {
            field->caret = text->size;
        }
        if (field->anchor > text->size)
        {
            field->anchor = text->size;
        }
        if (ui->active == id)
        {
            // NOTE: The press puts the caret under the mouse and, without shift, the anchor too; dragging moves only the
            // caret, which selects.
            f32 x = input->mouse.x - view.x + field->scroll.x;
            f32 y = input->mouse.y - top + field->scroll.y;
            field->caret = uiFieldHit(ui, text, x, y, lineHeight, password);
            if (uiPressed(ui) && !shift)
            {
                field->anchor = field->caret;
            }
        }
        edited = uiFieldHandleKeys(ui, text, multiline, password);
    }

    b32 focused = field->id == id;
    f32 caretW = fMax(fFloor(ui->scale), 1.0f);
    f32 caretX = 0.0f;
    f32 caretY = 0.0f;
    Vector2 scroll = {0};
    if (focused)
    {
        // NOTE: Scroll just enough to keep the caret in view.
        uptr lineStart = uiFieldLineStart(text, field->caret);
        caretX = uiFieldCaretX(ui, text, lineStart, field->caret, password);
        for (uptr i = 0; i < lineStart; i += 1)
        {
            if (text->data[i] == '\n')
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
    u32 frameColor = UI_COLOR_BORDER;
    if (hot)
    {
        frameColor = UI_COLOR_BORDER_HOT;
    }
    if (focused)
    {
        frameColor = UI_COLOR_ACTIVE;
    }
    uiDrawWidgetBox(ui, r, UI_COLOR_FIELD, frameColor);

    f32 originX = view.x - scroll.x;
    f32 originY = top - scroll.y;
    uiPushClip(ui, view);
    if (focused && field->caret != field->anchor)
    {
        // NOTE: One rect per line the selection touches.
        uptr start = uiFieldSelectionStart(field);
        uptr end = uiFieldSelectionEnd(field);
        uptr lineStart = 0;
        f32 y = originY;
        for (;;)
        {
            uptr lineEnd = uiFieldLineEnd(text, lineStart);
            if (start <= lineEnd && end >= lineStart)
            {
                uptr from = start > lineStart ? start : lineStart;
                uptr to = end < lineEnd ? end : lineEnd;
                f32 x0 = uiFieldCaretX(ui, text, lineStart, from, password);
                f32 x1 = uiFieldCaretX(ui, text, lineStart, to, password);
                uiDrawRect(ui, uiMakeRect(originX + x0, y, x1 - x0, lineHeight), UI_COLOR_SELECTION);
            }
            if (lineEnd >= end || lineEnd >= text->size)
            {
                break;
            }
            lineStart = lineEnd + 1;
            y += lineHeight;
        }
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
            Str32 stars = Str32Lit("****************************************************************");
            f32 starW = uiFieldStarWidth(ui);
            uptr left = text->size;
            while (left > 0)
            {
                Str32 chunk = stars;
                if (chunk.size > left)
                {
                    chunk.size = left;
                }
                txtDraw(ui->text, ui->list, uiClip(ui), chunk, &style, box);
                box.x += (f32)chunk.size * starW;
                left -= chunk.size;
            }
        }
        else
        {
            Str32 shown =
            {
                .data = text->data,
                .size = text->size,
            };
            txtDraw(ui->text, ui->list, uiClip(ui), shown, &style, box);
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
            widget->text = uidbgPushFrameStars(ui, text->size);
        }
        else
        {
            Str32 dumped =
            {
                .data = text->data,
                .size = text->size,
            };
            widget->text = uidbgPushFrameString(ui, dumped);
        }
    }
    if (edited || field->id != oldFocus || field->caret != oldCaret || field->anchor != oldAnchor)
    {
        ui->changed = 1;
    }
    return edited;
}

#undef MM_SCOPE_NAME
