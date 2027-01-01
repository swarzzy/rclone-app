#define MM_SCOPE_NAME "UI"

#include "UiInternal.h"
#include "Utf8.h"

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
#define UI_DROPDOWN_ARROW_SIZE 8.0f
#define UI_TAB_UNDERLINE_HEIGHT 3.0f
#define UI_SPLITTER_HEIGHT 8.0f
#define UI_SPLITTER_HANDLE_WIDTH 36.0f
#define UI_SPLITTER_MIN_PANE_HEIGHT 48.0f
#define UI_TREE_ROW_INSET 8.0f
#define UI_TREE_ROW_INDENT 18.0f
#define UI_TREE_ROW_MARKER_WIDTH 16.0f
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

// NOTE: 32-bit FNV-1a (Fowler-Noll-Vo).
#define UI_HASH_OFFSET_BASIS 2166136261u
#define UI_HASH_PRIME 16777619u

// NOTE: 0 means "no widget", so it is never returned.
u32 uiHash(Str8 data, u32 seed)
{
    u32 hash = UI_HASH_OFFSET_BASIS ^ seed;
    for (uptr i = 0; i < data.size; i += 1)
    {
        hash ^= data.data[i];
        hash *= UI_HASH_PRIME;
    }
    return hash ? hash : 1;
}

// NOTE: As uiHash, with the number in place of one byte.
static u32 uiHashIndex(u32 index, u32 seed)
{
    u32 hash = (UI_HASH_OFFSET_BASIS ^ seed ^ index) * UI_HASH_PRIME;
    return hash ? hash : 1;
}

static u32 uiGetParentId(UiContext* ui)
{
    if (ui->idCount == 0)
    {
        return 0;
    }
    return ui->ids[ui->idCount - 1];
}

static u32 uiMakeId(UiContext* ui, Str8 label)
{
    return uiHash(label, uiGetParentId(ui));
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
    u32 id = uiHashIndex(index, uiGetParentId(ui));
    uiPushRawId(ui, id);
}

void uiPopId(UiContext* ui)
{
    Assert(ui->idCount > 0);
    ui->idCount -= 1;
}

static b32 uiRectContains(UiRect rect, Vector2 point)
{
    return point.x >= rect.x && point.y >= rect.y && point.x < rect.x + rect.w && point.y < rect.y + rect.h;
}

static DrawRect uiGetClip(UiContext* ui)
{
    return ui->clips[ui->clipCount - 1];
}

static UiRect uiIntersectClip(UiRect rect, DrawRect clip)
{
    f32 x0 = fMax(rect.x, (f32)clip.x0);
    f32 y0 = fMax(rect.y, (f32)clip.y0);
    f32 x1 = fMin(rect.x + rect.w, (f32)clip.x1);
    f32 y1 = fMin(rect.y + rect.h, (f32)clip.y1);
    return uiMakeRect(x0, y0, fMax(x1 - x0, 0.0f), fMax(y1 - y0, 0.0f));
}

static void uiPushClip(UiContext* ui, UiRect rect)
{
    if (ui->clipCount == UI_MAX_DEPTH)
    {
        InvalidPath;
        return;
    }
    UiRect cut = uiIntersectClip(rect, uiGetClip(ui));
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
static b32 uiIsHovered(UiContext* ui, u32 id, UiRect rect)
{
    if (ui->popup.ownerId && ui->popup.ownerId != id)
    {
        return 0;
    }
    UiRect visible = uiIntersectClip(rect, uiGetClip(ui));
    return uiRectContains(visible, ui->input->mouse);
}

// NOTE: Hot draws the hover look: hovered, and no other widget is held.
static b32 uiIsHot(UiContext* ui, u32 id, b32 isHovered)
{
    return isHovered && (ui->activeId == 0 || ui->activeId == id);
}

static u32 uiGetWidgetColor(UiContext* ui, u32 id, b32 isHot)
{
    if (ui->activeId == id)
    {
        return UI_COLOR_ACTIVE;
    }
    if (isHot)
    {
        return UI_COLOR_HOT;
    }
    return UI_COLOR_WIDGET;
}

static b32 uiIsPressed(UiContext* ui)
{
    return ui->input->mouseButtons[MouseButton_Left].pressCount > 0;
}

// NOTE: A release that a later press in the same update canceled doesn't count: the button is down again.
static b32 uiIsReleased(UiContext* ui)
{
    ButtonState* left = &ui->input->mouseButtons[MouseButton_Left];
    return left->releaseCount > 0 && !left->isDown;
}

static void uiSetActive(UiContext* ui, u32 id)
{
    ui->activeId = id;
    ui->wasActiveSeen = 1;
    ui->hasChanged = 1;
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
    if (id == ui->activeId)
    {
        ui->wasActiveSeen = 1;
        flags |= UiWidgetFlag_Active;
    }

    UiWidget* widget = &frame->widgets[frame->count++];
    widget->id = id;

    widget->parentId = ui->containerId;
    widget->type = type;
    widget->rect = rect;
    widget->visible = uiIntersectClip(rect, uiGetClip(ui));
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

static void uiDrawRect(UiContext* ui, UiRect rect, u32 color)
{
    rListSetState(ui->list, uiGetClip(ui), RENDER_WHITE_TEXTURE, DrawShader_Textured);
    DrawVertex vertices[4] =
    {
        {.position = MakeVector2(rect.x, rect.y), .uv = MakeVector2(0.0f, 0.0f), .color = color},
        {.position = MakeVector2(rect.x + rect.w, rect.y), .uv = MakeVector2(1.0f, 0.0f), .color = color},
        {.position = MakeVector2(rect.x + rect.w, rect.y + rect.h), .uv = MakeVector2(1.0f, 1.0f), .color = color},
        {.position = MakeVector2(rect.x, rect.y + rect.h), .uv = MakeVector2(0.0f, 1.0f), .color = color},
    };
    u32 indices[6] = {0, 1, 2, 0, 2, 3};
    rListPush(ui->list, vertices, 4, indices, 6);
}

// NOTE: A sprite that isn't loaded gets a placeholder square.
static void uiDrawSprite(UiContext* ui, UiSprite sprite, UiRect rect, u32 color)
{
    const Sprite* loadedSprite = uiGetSprite(sprite);
    if (loadedSprite->texture == RENDER_WHITE_TEXTURE)
    {
        uiDrawRect(ui, rect, UI_COLOR_NO_ICON);
        return;
    }
    rListPushSprite(ui->list, uiGetClip(ui), loadedSprite, rect.x, rect.y, rect.w, rect.h, color);
}

static void uiDrawRoundedRect(UiContext* ui, UiRect rect, f32 radius, u32 color)
{
    if (rect.w <= 0.0f || rect.h <= 0.0f)
    {
        return;
    }
    Sprite circle = *uiGetSprite(UiSprite_Circle);
    circle.cornerSize = fMin(radius, 0.5f * fMin(rect.w, rect.h));
    if (circle.cornerSize <= 0.0f || circle.texture == RENDER_WHITE_TEXTURE)
    {
        uiDrawRect(ui, rect, color);
        return;
    }
    rListPushSprite(ui->list, uiGetClip(ui), &circle, rect.x, rect.y, rect.w, rect.h, color);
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
static f32 uiDrawIcon(UiContext* ui, UiIcon icon, f32 x, UiRect rect)
{
    f32 size = (icon.size > 0.0f ? icon.size : UI_NO_ICON_SIZE) * ui->scale;
    f32 y = fFloor(rect.y + (rect.h - size) * 0.5f);
    uiDrawSprite(ui, icon.sprite, uiMakeRect(fFloor(x), y, size, size), icon.color);
    return size;
}

static TextBox uiMakeTextBox(UiRect rect)
{
    TextBox box =
    {
        .x = rect.x,
        .y = rect.y,
        .w = rect.w,
        .h = rect.h,
    };
    return box;
}

// NOTE: The label on one line from x, centered vertically in r and cut at maxX.
static void uiDrawLabel(UiContext* ui, Str8 label, f32 x, f32 maxX, UiRect rect)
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
    UiRect box = uiMakeRect(x, rect.y, maxX - x, rect.h);
    uiPushClip(ui, box);
    txtDraw(ui->text, ui->list, uiGetClip(ui), label, &style, uiMakeTextBox(box));
    uiPopClip(ui);
}

// Layout.

static UiLayout* uiGetLayout(UiContext* ui)
{
    return &ui->layouts[ui->layoutCount - 1];
}

static void uiPushLayout(UiContext* ui, UiRect rect, b32 isRow)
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
        .isRow = isRow,
    };
    ui->layouts[ui->layoutCount++] = layout;
}

// NOTE: Pixels; 0 is what is left of the row or column.
static f32 uiGetLayoutWidth(UiContext* ui, f32 width)
{
    if (width > 0.0f)
    {
        return width;
    }
    UiLayout* layout = uiGetLayout(ui);
    return layout->rect.x + layout->rect.w - layout->x;
}

// NOTE: Takes the next rect from the current row or column. width and height are pixels. Width 0 fills what is
// left of the row or column; height 0 fills what is left of a column with a height (the window's, not a scrollview's).
static UiRect uiTakeLayoutRect(UiContext* ui, f32 width, f32 height)
{
    UiLayout* layout = uiGetLayout(ui);
    f32 spacing = UI_SPACING * ui->scale;
    f32 pixelWidth = uiGetLayoutWidth(ui, width);
    f32 pixelHeight = height;
    if (pixelHeight <= 0.0f && !layout->isRow)
    {
        pixelHeight = layout->rect.y + layout->rect.h - layout->y;
    }
    UiRect rect = uiMakeRect(fFloor(layout->x), fFloor(layout->y), fFloor(fMax(pixelWidth, 0.0f)), fFloor(fMax(pixelHeight, 0.0f)));
    if (layout->isRow)
    {
        layout->x += rect.w + spacing;
        layout->rowHeight = fMax(layout->rowHeight, rect.h);
    }
    else
    {
        layout->y += rect.h + spacing;
    }
    return rect;
}

void uiBeginRow(UiContext* ui)
{
    UiLayout* parent = uiGetLayout(ui);
    f32 width = parent->rect.x + parent->rect.w - parent->x;
    UiRect rect = uiMakeRect(parent->x, parent->y, width, parent->rect.y + parent->rect.h - parent->y);
    uiPushLayout(ui, rect, 1);
}

void uiEndRow(UiContext* ui)
{
    Assert(ui->layoutCount > 1 && uiGetLayout(ui)->isRow);
    UiLayout row = *uiGetLayout(ui);
    ui->layoutCount -= 1;
    if (row.rowHeight <= 0.0f)
    {
        // NOTE: An empty row takes no space. Passing height 0 on would mean "fill the column".
        return;
    }
    f32 usedWidth = fMax(row.x - row.rect.x - UI_SPACING * ui->scale, 0.0f);
    // NOTE: A row is one widget to its parent.
    uiTakeLayoutRect(ui, fMax(usedWidth, 1.0f), row.rowHeight);
}

static void uiBeginFrame(UiContext* ui, SysInput* input, DrawList* list)
{
    b32 isModalFrame = ui->modalInput != 0;
    if (ui->wasModalFrame != isModalFrame)
    {
        ui->activeId = 0;
        ui->field.id = 0;
        ui->popup.ownerId = 0;
        ui->wheelTargetId = 0;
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
    ui->hasChanged = 0;
    ui->wasActiveSeen = 0;
    ui->popup.wasOwnerSeen = 0;
    ui->field.wasSeen = 0;
    ui->hasCopied = 0;
    ui->nextWheelTargetId = 0;
    ui->current->count = 0;
    ui->current->stringsSize = 0;
    ui->idCount = 0;
    ui->scrollCount = 0;
    ui->containerId = 0;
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
    f32 areaWidth = fMax((f32)input->windowWidth - 2.0f * padding, 0.0f);
    f32 areaHeight = fMax((f32)input->windowHeight - 2.0f * padding, 0.0f);
    UiRect area = uiMakeRect(padding, padding, areaWidth, areaHeight);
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
    f32 paddingPixels = UI_SPACING * ui->scale;
    // NOTE: On top of everything and outside any scrollview's clip.
    ui->clipCount = 1;
    uiDrawWidgetBox(ui, popup->rect, UI_COLOR_POPUP, UI_COLOR_BORDER);
    for (u32 i = 0; i < popup->itemCount; i += 1)
    {
        UiRect rect = uiMakeRect(popup->rect.x, popup->rect.y + (f32)i * itemHeight, popup->rect.w, itemHeight);
        // NOTE: One pixel in, so the list's border stays visible.
        UiRect highlight = uiMakeRect(rect.x + 1.0f, rect.y + 1.0f, rect.w - 2.0f, rect.h - 2.0f);
        if ((i32)i == popup->hoveredIndex)
        {
            uiDrawWidgetBox(ui, highlight, UI_COLOR_HOT, 0);
        }
        else if (i == popup->selectedIndex)
        {
            uiDrawWidgetBox(ui, highlight, UI_COLOR_WIDGET, 0);
        }
        f32 x = rect.x + paddingPixels;
        if (popup->items[i].icon.size > 0.0f)
        {
            x += uiDrawIcon(ui, popup->items[i].icon, x, rect) + paddingPixels;
        }
        uiDrawLabel(ui, popup->items[i].label, x, rect.x + rect.w - paddingPixels, rect);
    }
}

b32 uiEnd(UiContext* ui)
{
    Assert(ui->idCount == 0 && ui->layoutCount == 1 && ui->clipCount == 1 && ui->scrollCount == 0);
    if (ui->popup.ownerId && !ui->popup.wasOwnerSeen)
    {
        ui->popup.ownerId = 0;
        ui->hasChanged = 1;
    }
    if (ui->popup.ownerId)
    {
        uiDrawPopup(ui);
    }
    // NOTE: Glyphs that didn't fit the atlas were skipped; the atlas grows next frame, so draw one more.
    if (ui->text)
    {
        b32 needsAnotherFrame = txtEndFrame(ui->text);
        if (needsAnotherFrame)
        {
            ui->hasChanged = 1;
        }
    }

    if (ui->field.id && !ui->field.wasSeen)
    {
        ui->field.id = 0;
        ui->hasChanged = 1;
    }
    // NOTE: Active ends with the mouse button, or when its widget stopped being drawn.
    SysInput* input = ui->modalInput ? ui->modalInput : ui->input;
    if (ui->activeId && (!ui->wasActiveSeen || !input->mouseButtons[MouseButton_Left].isDown))
    {
        ui->activeId = 0;
        ui->hasChanged = 1;
    }
    if (ui->wheelTargetId != ui->nextWheelTargetId)
    {
        ui->wheelTargetId = ui->nextWheelTargetId;
    }
    ui->modalInput = 0;

    UiFrameWidgets* finished = ui->current;
    ui->current = ui->last;
    ui->last = finished;
    ui->frame += 1;
    return ui->hasChanged;
}

// Widgets.

// NOTE: icon is 0 for a button without one; an icon that failed to load still gets its placeholder square.
static b32 uiButtonWithIcon(UiContext* ui, Str8 label, const UiIcon* icon, f32 width, b32 isEnabled)
{
    u32 id = uiMakeId(ui, label);
    UiRect rect = uiTakeLayoutRect(ui, width * ui->scale, UI_WIDGET_HEIGHT * ui->scale);
    b32 isHovered = isEnabled && uiIsHovered(ui, id, rect);
    if (isHovered && uiIsPressed(ui) && !ui->activeId)
    {
        uiSetActive(ui, id);
    }
    b32 isClicked = ui->activeId == id && uiIsReleased(ui) && isHovered;
    if (isClicked)
    {
        ui->hasChanged = 1;
    }

    b32 isHot = uiIsHot(ui, id, isHovered);
    u32 color = isEnabled ? uiGetWidgetColor(ui, id, isHot) : UI_COLOR_TRACK;
    uiDrawWidgetBox(ui, rect, color, 0);
    f32 paddingPixels = UI_SPACING * ui->scale;
    f32 x = rect.x + paddingPixels;
    if (icon)
    {
        x += uiDrawIcon(ui, *icon, x, rect) + paddingPixels;
    }
    uiDrawLabel(ui, label, x, rect.x + rect.w - paddingPixels, rect);
    u32 flags = isHot ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Button, label, rect, flags, 0.0f);
    return isClicked;
}

b32 uiButton(UiContext* ui, Str8 label, f32 width)
{
    return uiButtonWithIcon(ui, label, 0, width, 1);
}

void uiDisabledButton(UiContext* ui, Str8 label, f32 width)
{
    uiButtonWithIcon(ui, label, 0, width, 0);
}

b32 uiIconButton(UiContext* ui, Str8 label, UiIcon icon, f32 width)
{
    return uiButtonWithIcon(ui, label, &icon, width, 1);
}

void uiIcon(UiContext* ui, Str8 label, UiIcon icon)
{
    u32 id = uiMakeId(ui, label);
    f32 size = (icon.size > 0.0f ? icon.size : UI_NO_ICON_SIZE) * ui->scale;
    UiRect rect = uiTakeLayoutRect(ui, size, size);
    uiDrawIcon(ui, icon, rect.x, rect);
    u32 flags = uiIsHovered(ui, id, rect) ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Icon, label, rect, flags, (f32)icon.sprite);
}

b32 uiSlider(UiContext* ui, Str8 label, f32* value, f32 min, f32 max, f32 width)
{
    Assert(max > min);
    u32 id = uiMakeId(ui, label);
    UiRect rect = uiTakeLayoutRect(ui, width * ui->scale, UI_SLIDER_HEIGHT * ui->scale);
    f32 handleWidth = UI_SLIDER_HANDLE * ui->scale;
    b32 isHovered = uiIsHovered(ui, id, rect);
    if (isHovered && uiIsPressed(ui) && !ui->activeId)
    {
        uiSetActive(ui, id);
    }

    f32 oldValue = *value;
    if (ui->activeId == id && rect.w > handleWidth)
    {
        // NOTE: The handle's center follows the mouse.
        f32 handleLeft = ui->input->mouse.x - 0.5f * handleWidth;
        f32 fraction = fClamp(0.0f, (handleLeft - rect.x) / (rect.w - handleWidth), 1.0f);
        *value = min + fraction * (max - min);
    }
    b32 isChanged = *value != oldValue;
    if (isChanged)
    {
        ui->hasChanged = 1;
    }

    f32 fraction = fClamp(0.0f, (*value - min) / (max - min), 1.0f);
    f32 handleX = fFloor(rect.x + fraction * (rect.w - handleWidth));
    f32 trackHeight = fFloor(rect.h / 3.0f);
    UiRect track = uiMakeRect(rect.x, rect.y + fFloor((rect.h - trackHeight) * 0.5f), rect.w, trackHeight);
    UiRect fill = uiMakeRect(track.x, track.y, handleX - rect.x + 0.5f * handleWidth, track.h);
    UiRect handle = uiMakeRect(handleX, rect.y, handleWidth, rect.h);
    b32 isHot = uiIsHot(ui, id, isHovered);
    u32 handleColor = UI_COLOR_HANDLE;
    if (ui->activeId == id)
    {
        handleColor = UI_COLOR_ACTIVE;
    }
    else if (isHot)
    {
        handleColor = UI_COLOR_HANDLE_HOT;
    }

    uiDrawWidgetBox(ui, track, UI_COLOR_SLIDER_TRACK, 0);
    uiDrawWidgetBox(ui, fill, UI_COLOR_FILL, 0);
    uiDrawWidgetBox(ui, handle, handleColor, 0);
    u32 flags = isHot ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Slider, label, rect, flags, *value);
    return isChanged;
}

b32 uiDropdown(UiContext* ui, Str8 label, const UiItem* items, u32 itemCount, u32* selected, f32 width)
{
    u32 id = uiMakeId(ui, label);
    UiRect rect = uiTakeLayoutRect(ui, width * ui->scale, UI_WIDGET_HEIGHT * ui->scale);
    UiPopup* popup = &ui->popup;
    b32 isOpen = popup->ownerId == id;
    b32 isHovered = uiIsHovered(ui, id, rect);
    b32 isPicked = 0;

    if (isHovered && uiIsPressed(ui) && !ui->activeId)
    {
        // NOTE: The press toggles the list. The dropdown is active until the release so nothing else takes it.
        uiSetActive(ui, id);
        isOpen = !isOpen;
        popup->ownerId = isOpen ? id : 0;
    }

    if (isOpen)
    {
        popup->wasOwnerSeen = 1;
        popup->itemCount = itemCount;
        if (popup->itemCount > UI_MAX_POPUP_ITEMS)
        {
            popup->itemCount = UI_MAX_POPUP_ITEMS;
        }
        f32 itemHeight = UI_WIDGET_HEIGHT * ui->scale;
        f32 listHeight = (f32)popup->itemCount * itemHeight;
        // NOTE: Below the button, or above it when the window is too short.
        f32 listY = rect.y + rect.h;
        if (listY + listHeight > (f32)ui->input->windowHeight && rect.y - listHeight >= 0.0f)
        {
            listY = rect.y - listHeight;
        }
        popup->rect = uiMakeRect(rect.x, listY, rect.w, listHeight);
        popup->selectedIndex = *selected;
        popup->hoveredIndex = -1;
        popup->labelTextSize = 0;

        // NOTE: The popup draws over everything, so its items are hit-tested against the window, not the current clip.
        uiPushRawId(ui, id);
        u32 savedClipCount = ui->clipCount;
        ui->clipCount = 1;
        u32 savedContainerId = ui->containerId;
        ui->containerId = id;
        Vector2 mouse = ui->input->mouse;
        for (u32 i = 0; i < popup->itemCount; i += 1)
        {
            UiRect itemRect = uiMakeRect(rect.x, listY + (f32)i * itemHeight, rect.w, itemHeight);
            u32 itemId = uiHashIndex(i, id);
            // NOTE: The dropdown itself is active on the update that opened the list; that doesn't block hovering it.
            b32 isHeldElsewhere = ui->activeId != 0 && ui->activeId != id && ui->activeId != itemId;
            b32 isItemHovered = uiRectContains(itemRect, mouse) && !isHeldElsewhere;
            if (isItemHovered)
            {
                popup->hoveredIndex = (i32)i;
            }

            if (isItemHovered && uiIsPressed(ui) && !ui->activeId)
            {
                uiSetActive(ui, itemId);
            }

            if (ui->activeId == itemId && uiIsReleased(ui) && uiRectContains(itemRect, mouse))
            {
                isPicked = *selected != i;
                *selected = i;
                popup->ownerId = 0;
                ui->hasChanged = 1;
            }

            u32 itemFlags = isItemHovered ? UiWidgetFlag_Hot : 0;
            uiAddFrameWidget(ui, itemId, UiWidgetType_DropdownItem, items[i].label, itemRect, itemFlags, (f32)i);

            // NOTE: The popup keeps its own copy of the label for uiEnd; a label that doesn't fit is drawn empty.
            Str8 itemLabel = items[i].label;
            Str8 copy = {0};
            if (itemLabel.size <= UI_MAX_POPUP_LABEL_SIZE - popup->labelTextSize)
            {
                copy.data = popup->labelText + popup->labelTextSize;
                copy.size = itemLabel.size;
                memcpy(copy.data, itemLabel.data, itemLabel.size);
                popup->labelTextSize += itemLabel.size;
            }
            popup->items[i].label = copy;
            popup->items[i].icon = items[i].icon;
        }
        ui->clipCount = savedClipCount;
        ui->containerId = savedContainerId;
        uiPopId(ui);

        // NOTE: A press anywhere else, or Escape, closes the list without picking.
        b32 isPressedOutside = uiIsPressed(ui) && !ui->activeId && !uiRectContains(popup->rect, mouse);
        if (isPressedOutside || sysGetKeyPressCount(ui->input, Key_Escape))
        {
            popup->ownerId = 0;
            ui->hasChanged = 1;
            if (isPressedOutside)
            {
                // NOTE: The press only closes; holding active stops the widget under it from taking it this frame.
                uiSetActive(ui, id);
            }
        }
        isOpen = popup->ownerId == id;
    }

    b32 isHot = uiIsHot(ui, id, isHovered);
    u32 color = uiGetWidgetColor(ui, id, isHot);
    if (isOpen)
    {
        color = UI_COLOR_ACTIVE;
    }
    uiDrawWidgetBox(ui, rect, color, UI_COLOR_BORDER);
    f32 paddingPixels = UI_SPACING * ui->scale;
    f32 arrowSize = UI_DROPDOWN_ARROW_SIZE * ui->scale;
    f32 x = rect.x + paddingPixels;
    if (*selected < itemCount)
    {
        if (items[*selected].icon.size > 0.0f)
        {
            x += uiDrawIcon(ui, items[*selected].icon, x, rect) + paddingPixels;
        }
        uiDrawLabel(ui, items[*selected].label, x, rect.x + rect.w - 2.0f * paddingPixels - arrowSize, rect);
    }
    // NOTE: A down-pointing triangle at the right edge.
    f32 arrowX = rect.x + rect.w - paddingPixels - arrowSize;
    f32 arrowY = rect.y + fFloor((rect.h - 0.5f * arrowSize) * 0.5f);
    rListSetState(ui->list, uiGetClip(ui), RENDER_WHITE_TEXTURE, DrawShader_Textured);
    DrawVertex vertices[3] =
    {
        {.position = MakeVector2(arrowX, arrowY), .color = UI_COLOR_HANDLE},
        {.position = MakeVector2(arrowX + arrowSize, arrowY), .color = UI_COLOR_HANDLE},
        {.position = MakeVector2(arrowX + 0.5f * arrowSize, arrowY + 0.5f * arrowSize), .color = UI_COLOR_HANDLE},
    };
    u32 indices[3] = {0, 1, 2};
    rListPush(ui->list, vertices, 3, indices, 3);

    u32 flags = 0;
    if (isHot)
    {
        flags |= UiWidgetFlag_Hot;
    }
    if (isOpen)
    {
        flags |= UiWidgetFlag_Open;
    }
    uiAddFrameWidget(ui, id, UiWidgetType_Dropdown, label, rect, flags, (f32)*selected);
    return isPicked;
}

void uiText(UiContext* ui, Str8 text, const TextStyle* style, f32 width, f32 height)
{
    u32 id = uiMakeId(ui, text);
    TextStyle scaled = *style;
    scaled.scale = ui->scale;
    f32 pixelWidth = fFloor(fMax(uiGetLayoutWidth(ui, width * ui->scale), 0.0f));
    Vector2 size = {0};
    if (ui->text)
    {
        TextBox measureBox =
        {
            .w = pixelWidth,
        };
        size = txtDraw(ui->text, 0, uiGetClip(ui), text, &scaled, measureBox);
    }
    f32 pixelHeight = height * ui->scale;
    if (pixelHeight <= 0.0f)
    {
        // NOTE: At least a pixel: height 0 would fill the column.
        pixelHeight = fMax(fCeil(size.y), 1.0f);
    }
    UiRect rect = uiTakeLayoutRect(ui, pixelWidth, pixelHeight);
    if (ui->text)
    {
        uiPushClip(ui, rect);
        txtDraw(ui->text, ui->list, uiGetClip(ui), text, &scaled, uiMakeTextBox(rect));
        uiPopClip(ui);
    }
    uiAddFrameWidget(ui, id, UiWidgetType_Text, text, rect, 0, size.x);
}

void uiBeginScroll(UiContext* ui, Str8 label, UiScroll* scroll, f32 width, f32 height, f32 padding)
{
    if (ui->scrollCount == UI_MAX_DEPTH)
    {
        InvalidPath;
        return;
    }
    u32 id = uiMakeId(ui, label);
    UiRect rect = uiTakeLayoutRect(ui, width * ui->scale, height * ui->scale);
    f32 barWidth = UI_SCROLLBAR_WIDTH * ui->scale;
    UiRect content = uiMakeRect(rect.x, rect.y, fMax(rect.w - barWidth, 0.0f), rect.h);
    UiRect bar = uiMakeRect(rect.x + content.w, rect.y, rect.w - content.w, rect.h);

    // NOTE: The content height is last frame's, so a list that grew this frame scrolls fully only from the next one.
    f32 maxOffset = fMax(scroll->contentHeight - rect.h, 0.0f);
    if (ui->wheelTargetId == id && ui->input->wheel != 0.0f && !ui->popup.ownerId)
    {
        scroll->offset -= ui->input->wheel * UI_WHEEL_STEP * ui->scale;
        ui->hasChanged = 1;
    }

    u32 barId = uiHash(Str8Lit("#scrollbar"), id);
    scroll->offset = fClamp(0.0f, scroll->offset, maxOffset);
    // NOTE: The thumb is as tall as the visible share of the content, but never too small to grab.
    f32 thumbHeight = rect.h;
    f32 thumbY = rect.y;
    if (maxOffset > 0.0f)
    {
        thumbHeight = fMax(rect.h * rect.h / scroll->contentHeight, UI_SCROLLBAR_MIN_THUMB * ui->scale);
        thumbHeight = fMin(thumbHeight, rect.h);
        thumbY = rect.y + scroll->offset / maxOffset * (rect.h - thumbHeight);
    }
    f32 travel = rect.h - thumbHeight;
    b32 isBarHovered = uiIsHovered(ui, barId, bar);
    if (isBarHovered && uiIsPressed(ui) && !ui->activeId && maxOffset > 0.0f)
    {
        // NOTE: Grabbing the thumb keeps the grab point under the mouse; a press on the track centers the thumb there first.
        f32 mouseY = ui->input->mouse.y;
        ui->grabOffset = 0.5f * thumbHeight;
        if (mouseY >= thumbY && mouseY < thumbY + thumbHeight)
        {
            ui->grabOffset = mouseY - thumbY;
        }
        uiSetActive(ui, barId);
    }
    if (ui->activeId == barId && travel > 0.0f)
    {
        f32 oldOffset = scroll->offset;
        f32 fraction = fClamp(0.0f, (ui->input->mouse.y - ui->grabOffset - rect.y) / travel, 1.0f);
        scroll->offset = fraction * maxOffset;
        thumbY = rect.y + fraction * travel;
        if (scroll->offset != oldOffset)
        {
            ui->hasChanged = 1;
        }
    }

    uiDrawRect(ui, rect, UI_COLOR_TRACK);
    if (maxOffset > 0.0f)
    {
        b32 isHot = uiIsHot(ui, barId, isBarHovered);
        UiRect thumb = uiMakeRect(bar.x, fFloor(thumbY), bar.w, fFloor(thumbHeight));
        u32 thumbColor = uiGetWidgetColor(ui, barId, isHot);
        uiDrawWidgetBox(ui, thumb, thumbColor, 0);
    }
    uiAddFrameWidget(ui, id, UiWidgetType_Scroll, label, rect, 0, scroll->offset);
    uiPushRawId(ui, id);
    u32 savedContainerId = ui->containerId;
    ui->containerId = id;
    u32 barFlags = isBarHovered ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, barId, UiWidgetType_Scrollbar, Str8Lit("#scrollbar"), bar, barFlags, scroll->offset);

    f32 paddingPixels = padding * ui->scale;
    f32 contentTop = rect.y + paddingPixels - fFloor(scroll->offset);
    UiScrollFrame frame =
    {
        .id = id,
        .scroll = scroll,
        .rect = rect,
        .contentTop = contentTop,
        .padding = paddingPixels,
        .savedContainerId = savedContainerId,
    };
    ui->scrolls[ui->scrollCount++] = frame;
    uiPushClip(ui, content);
    UiRect inner = uiMakeRect(content.x + paddingPixels, contentTop, fMax(content.w - 2.0f * paddingPixels, 0.0f), 0.0f);
    uiPushLayout(ui, inner, 0);
}

void uiEndScroll(UiContext* ui)
{
    Assert(ui->scrollCount > 0);
    UiScrollFrame frame = ui->scrolls[--ui->scrollCount];
    UiLayout layout = *uiGetLayout(ui);
    ui->layoutCount -= 1;
    uiPopClip(ui);
    uiPopId(ui);
    ui->containerId = frame.savedContainerId;

    // NOTE: Padding, the widgets, padding. The layout's y is one spacing past the last widget.
    f32 widgetsHeight = fMax(layout.y - frame.contentTop - UI_SPACING * ui->scale, 0.0f);
    f32 contentHeight = widgetsHeight + 2.0f * frame.padding;
    if (frame.scroll->contentHeight != contentHeight)
    {
        frame.scroll->contentHeight = contentHeight;
        ui->hasChanged = 1;
    }

    // NOTE: Inner scrollviews end first, so the first one to claim the mouse is the innermost.
    UiRect visible = uiIntersectClip(frame.rect, uiGetClip(ui));
    if (!ui->nextWheelTargetId && uiRectContains(visible, ui->input->mouse))
    {
        ui->nextWheelTargetId = frame.id;
    }
}

UiList uiBeginList(UiContext* ui, u32 rowCount, f32 rowHeight)
{
    Assert(ui->scrollCount > 0 && !uiGetLayout(ui)->isRow);
    UiLayout* layout = uiGetLayout(ui);
    // NOTE: The clip is the scrollview's content cut by every view around it.
    DrawRect view = uiGetClip(ui);
    // NOTE: A row advances the layout by its floored height plus the spacing, as uiTakeLayoutRect does.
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
    uiGetLayout(ui)->y = list.top + (f32)list.rowCount * list.rowStep;
}

// NOTE: Its own id goes on the ID stack, so the widgets inside may reuse its label.
b32 uiBeginItem(UiContext* ui, Str8 label, f32 height, b32 isSelected)
{
    u32 id = uiMakeId(ui, label);
    UiRect rect = uiTakeLayoutRect(ui, 0.0f, height * ui->scale);
    b32 isHovered = uiIsHovered(ui, id, rect);
    if (isHovered && uiIsPressed(ui) && !ui->activeId)
    {
        uiSetActive(ui, id);
    }
    b32 isClicked = ui->activeId == id && uiIsReleased(ui) && isHovered;
    if (isClicked)
    {
        ui->hasChanged = 1;
    }

    b32 isHot = uiIsHot(ui, id, isHovered);
    if (isSelected)
    {
        uiDrawRect(ui, rect, UI_COLOR_SELECTION);
    }
    else if (isHot || ui->activeId == id)
    {
        uiDrawRect(ui, rect, uiGetWidgetColor(ui, id, isHot));
    }

    u32 flags = isHot ? UiWidgetFlag_Hot : 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Item, label, rect, flags, isSelected ? 1.0f : 0.0f);
    uiPushRawId(ui, id);
    uiPushLayout(ui, rect, 1);
    uiGetLayout(ui)->savedContainerId = ui->containerId;
    ui->containerId = id;
    return isClicked;
}

void uiEndItem(UiContext* ui)
{
    Assert(ui->layoutCount > 1 && uiGetLayout(ui)->isRow);
    ui->containerId = uiGetLayout(ui)->savedContainerId;
    // NOTE: uiBeginItem already moved the parent layout past the item.
    ui->layoutCount -= 1;
    uiPopId(ui);
}

static b32 uiClickRect(UiContext* ui, u32 id, b32 isHovered)
{
    if (isHovered && uiIsPressed(ui) && !ui->activeId)
    {
        uiSetActive(ui, id);
    }
    b32 isClicked = ui->activeId == id && uiIsReleased(ui) && isHovered;
    ui->hasChanged |= isClicked;
    return isClicked;
}

static Vector2 uiDragRect(UiContext* ui, u32 id, UiRect rect)
{
    Vector2 mouse = ui->input->mouse;
    Vector2 delta = {0};
    if (uiIsHovered(ui, id, rect) && uiIsPressed(ui) && !ui->activeId)
    {
        ui->dragOffset = mouse;
        uiSetActive(ui, id);
    }
    if (ui->activeId == id)
    {
        delta.x = mouse.x - ui->dragOffset.x;
        delta.y = mouse.y - ui->dragOffset.y;
        ui->dragOffset = mouse;
        ui->hasChanged |= delta.x != 0.0f || delta.y != 0.0f;
    }
    return delta;
}

static void uiOpenRegion(UiContext* ui, UiRect rect, f32 padding)
{
    uiPushClip(ui, rect);
    f32 paddingPixels = padding * ui->scale;
    UiRect inner = uiMakeRect(rect.x + paddingPixels, rect.y + paddingPixels, fMax(rect.w - 2.0f * paddingPixels, 0.0f),
        fMax(rect.h - 2.0f * paddingPixels, 0.0f));
    uiPushLayout(ui, inner, 0);
}

UiRect uiReserveLayoutRect(UiContext* ui, f32 width, f32 height)
{
    UiLayout* layout = uiGetLayout(ui);
    f32 availableWidth = fMax(uiGetLayoutWidth(ui, 0.0f), 0.0f);
    f32 availableHeight = fMax(layout->rect.y + layout->rect.h - layout->y, 0.0f);
    f32 pixelsWide = width > 0.0f ? fMin(width * ui->scale, availableWidth) : availableWidth;
    f32 pixelsHigh = height > 0.0f ? fMin(height * ui->scale, availableHeight) : availableHeight;
    return uiTakeLayoutRect(ui, pixelsWide, pixelsHigh);
}

f32 uiGetRemainingLayoutWidth(UiContext* ui)
{
    return fMax(uiGetLayoutWidth(ui, 0.0f), 0.0f) / ui->scale;
}

f32 uiGetRemainingLayoutHeight(UiContext* ui)
{
    UiLayout* layout = uiGetLayout(ui);
    return fMax(layout->rect.y + layout->rect.h - layout->y, 0.0f) / ui->scale;
}

void uiBeginRegion(UiContext* ui, f32 width, f32 height, f32 padding)
{
    UiRect rect = uiReserveLayoutRect(ui, width, height);
    uiOpenRegion(ui, rect, padding);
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

static UiRect uiGetWindowRect(UiContext* ui, const UiWindow* window)
{
    f32 width = (f32)ui->input->windowWidth;
    f32 height = (f32)ui->input->windowHeight;
    if (window->isMaximized)
    {
        return uiMakeRect(0.0f, 0.0f, width, height);
    }
    f32 panelWidth = fMin(fMax(window->width, UI_WINDOW_MIN_WIDTH) * ui->scale, width);
    f32 panelHeight = fMin(fMax(window->height, UI_WINDOW_MIN_HEIGHT) * ui->scale, height);
    f32 x = fClamp(0.0f, window->x * ui->scale, width - panelWidth);
    f32 y = fClamp(0.0f, window->y * ui->scale, height - panelHeight);
    return uiMakeRect(x, y, panelWidth, panelHeight);
}

static b32 uiDrawWindowButton(UiContext* ui, Str8 label, UiRect rect, UiSprite sprite)
{
    u32 id = uiMakeId(ui, label);
    b32 isHovered = uiIsHovered(ui, id, rect);
    b32 isClicked = uiClickRect(ui, id, isHovered);
    b32 isHot = uiIsHot(ui, id, isHovered);
    uiDrawRect(ui, rect, uiGetWidgetColor(ui, id, isHot));

    f32 iconSize = fFloor(fMin(UI_WINDOW_ICON_SIZE * ui->scale, fMin(rect.w, rect.h)));
    if (iconSize >= 2.0f)
    {
        f32 iconX = fFloor(rect.x + (rect.w - iconSize) * 0.5f);
        f32 iconY = fFloor(rect.y + (rect.h - iconSize) * 0.5f);
        uiDrawSprite(ui, sprite, uiMakeRect(iconX, iconY, iconSize, iconSize), UI_COLOR_TEXT);
    }

    uiAddFrameWidget(ui, id, UiWidgetType_Button, label, rect, isHot ? UiWidgetFlag_Hot : 0, 0.0f);
    return isClicked;
}

static UiRect uiDrawPanel(UiContext* ui, u32 id, UiWidgetType type, Str8 title, UiRect rect, f32 value)
{
    uiAddFrameWidget(ui, id, type, title, rect, 0, value);
    uiPushRawId(ui, id);
    ui->containerId = id;
    uiDrawRect(ui, rect, UI_COLOR_POPUP);
    f32 titleHeight = fMin(UI_WINDOW_TITLE_BAR_HEIGHT * ui->scale, rect.h);
    UiRect bar = uiMakeRect(rect.x, rect.y, rect.w, titleHeight);
    uiDrawRect(ui, bar, UI_COLOR_TRACK);
    return bar;
}

void uiBeginWindow(UiContext* ui, Str8 title, UiWindow* window, b32* isShown)
{
    u32 id = uiMakeId(ui, title);
    u32 gripId = uiHash(Str8Lit("Resize"), id);
    u32 dragId = uiHash(Str8Lit("Title bar"), id);
    UiRect rect = uiGetWindowRect(ui, window);
    f32 buttonSize = UI_WIDGET_HEIGHT * ui->scale;
    f32 titleHeight = fMin(UI_WINDOW_TITLE_BAR_HEIGHT * ui->scale, rect.h);
    f32 gripSize = fMin(UI_WINDOW_GRIP_SIZE * ui->scale, fMin(rect.w, rect.h));

    if (!window->isMaximized)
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

        rect = uiGetWindowRect(ui, window);
    }

    UiRect bar = uiDrawPanel(ui, id, UiWidgetType_Window, title, rect, window->isMaximized ? 1.0f : 0.0f);
    titleHeight = bar.h;
    buttonSize = fMin(buttonSize, rect.w * 0.5f);
    f32 controls = rect.x + rect.w - 2.0f * buttonSize;
    if (!window->isMaximized)
    {
        UiRect drag = uiMakeRect(rect.x, rect.y, controls - rect.x, titleHeight);
        uiAddFrameWidget(ui, dragId, UiWidgetType_Button, Str8Lit("Title bar"), drag, 0, 0.0f);
    }
    uiDrawLabel(ui, title, rect.x + UI_PADDING * ui->scale, controls, bar);

    f32 buttonHeight = fMin(buttonSize, titleHeight);
    f32 buttonY = bar.y + (bar.h - buttonHeight) * 0.5f;
    UiRect maximizeButtonRect = uiMakeRect(controls, buttonY, buttonSize, buttonHeight);
    UiRect closeButtonRect = uiMakeRect(controls + buttonSize, buttonY, buttonSize, buttonHeight);

    b32 wasMaximized = window->isMaximized;
    b32 isMaximizeClicked = uiDrawWindowButton(ui, Str8Lit("Maximize"), maximizeButtonRect, UiSprite_Maximize);
    if (isMaximizeClicked)
    {
        window->isMaximized = !window->isMaximized;
    }

    b32 isCloseClicked = uiDrawWindowButton(ui, Str8Lit("Close"), closeButtonRect, UiSprite_Close);
    if (isCloseClicked)
    {
        *isShown = 0;
    }

    ui->windowGripRect = uiMakeRect(rect.x + rect.w - gripSize, rect.y + rect.h - gripSize, 0.0f, 0.0f);
    if (!wasMaximized)
    {
        ui->windowGripRect.w = gripSize;
        ui->windowGripRect.h = gripSize;
        uiAddFrameWidget(ui, gripId, UiWidgetType_Button, Str8Lit("Resize"), ui->windowGripRect, 0, 0.0f);
    }

    f32 bodyHeight = fMax(rect.h - titleHeight - ui->windowGripRect.h, 0.0f);
    UiRect body = uiMakeRect(rect.x, rect.y + titleHeight, rect.w, bodyHeight);
    uiOpenRegion(ui, body, 0.0f);
}

void uiEndWindow(UiContext* ui)
{
    uiEndRegion(ui);
    UiRect grip = ui->windowGripRect;
    if (grip.w > 0.0f)
    {
        uiDrawRect(ui, grip, UI_COLOR_WIDGET);
        uiDrawLabel(ui, Str8Lit("/"), grip.x + grip.w / 3.0f, grip.x + grip.w, grip);
    }
    ui->containerId = 0;
    uiPopId(ui);
}

void uiBeginModal(UiContext* ui, Str8 title, f32 width, f32 height)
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
    ui->containerId = 0;
    uiPopId(ui);
    ui->input = &ui->backgroundInput;
}

void uiTabs(UiContext* ui, const Str8* labels, u32 count, u32* selected)
{
    Assert(count > 0);
    UiRect bar = uiReserveLayoutRect(ui, 0.0f, UI_TAB_BAR_HEIGHT);
    uiPushClip(ui, bar);
    u32 tabsId = uiMakeId(ui, Str8Lit("#tabs"));
    uiPushRawId(ui, tabsId);
    f32 width = bar.w / (f32)count;
    for (u32 index = 0; index < count; index += 1)
    {
        Str8 label = labels[index];
        u32 id = uiMakeId(ui, label);
        UiRect rect = uiMakeRect(bar.x + width * (f32)index, bar.y, width, bar.h);
        b32 isHovered = uiIsHovered(ui, id, rect);
        b32 isClicked = uiClickRect(ui, id, isHovered);
        if (isClicked)
        {
            *selected = index;
        }

        b32 isHot = uiIsHot(ui, id, isHovered);
        uiDrawRect(ui, rect, uiGetWidgetColor(ui, id, isHot));
        b32 isCurrent = index == *selected;
        if (isCurrent)
        {
            f32 thickness = UI_TAB_UNDERLINE_HEIGHT * ui->scale;
            UiRect line = uiMakeRect(rect.x, rect.y + fMax(rect.h - thickness, 0.0f), rect.w, fMin(rect.h, thickness));
            uiDrawRect(ui, line, UI_COLOR_ACTIVE);
        }

        f32 paddingPixels = UI_PADDING * ui->scale;
        uiDrawLabel(ui, label, rect.x + paddingPixels, rect.x + rect.w - paddingPixels, rect);
        uiAddFrameWidget(ui, id, UiWidgetType_Tab, label, rect, isHot ? UiWidgetFlag_Hot : 0, isCurrent ? 1.0f : 0.0f);
    }
    uiPopId(ui);
    uiPopClip(ui);
}

void uiBeginSplit(UiContext* ui, Str8 label, f32* topPaneFraction)
{
    UiRect area = uiReserveLayoutRect(ui, 0.0f, 0.0f);
    f32 thickness = fMin(UI_SPLITTER_HEIGHT * ui->scale, area.h);
    f32 range = area.h - thickness;
    f32 minimum = fMin(UI_SPLITTER_MIN_PANE_HEIGHT * ui->scale, range * 0.5f);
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

    b32 isHot = uiIsHot(ui, id, uiIsHovered(ui, id, bar));
    uiDrawRect(ui, bar, uiGetWidgetColor(ui, id, isHot));
    f32 handleWidth = fMin(UI_SPLITTER_HANDLE_WIDTH * ui->scale, bar.w);
    UiRect handle = uiMakeRect(bar.x + (bar.w - handleWidth) * 0.5f, bar.y + thickness * 0.375f,
        handleWidth, thickness * 0.25f);
    uiDrawRect(ui, handle, UI_COLOR_HANDLE);
    uiAddFrameWidget(ui, id, UiWidgetType_Splitter, label, bar, isHot ? UiWidgetFlag_Hot : 0, *topPaneFraction);

    ui->splitBottomRect = uiMakeRect(area.x, bar.y + thickness, area.w, range - height);
    uiOpenRegion(ui, uiMakeRect(area.x, area.y, area.w, height), 0.0f);
}

void uiBeginSplitBottomPane(UiContext* ui)
{
    uiEndRegion(ui);
    uiOpenRegion(ui, ui->splitBottomRect, 0.0f);
}

b32 uiCheckbox(UiContext* ui, Str8 label, b32* isChecked, f32 width)
{
    u32 id = uiMakeId(ui, label);
    UiRect rect = uiTakeLayoutRect(ui, width * ui->scale, UI_WIDGET_HEIGHT * ui->scale);
    b32 isHovered = uiIsHovered(ui, id, rect);
    b32 isClicked = uiClickRect(ui, id, isHovered);
    if (isClicked)
    {
        *isChecked = !*isChecked;
    }

    b32 isHot = uiIsHot(ui, id, isHovered);
    f32 boxSize = fFloor(UI_CHECKBOX_SIZE * ui->scale);
    UiRect box = uiMakeRect(rect.x, fFloor(rect.y + (rect.h - boxSize) * 0.5f), boxSize, boxSize);
    u32 boxColor = uiGetWidgetColor(ui, id, isHot);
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

    uiDrawLabel(ui, label, box.x + box.w + UI_SPACING * ui->scale, rect.x + rect.w, rect);
    uiAddFrameWidget(ui, id, UiWidgetType_Checkbox, label, rect, isHot ? UiWidgetFlag_Hot : 0, *isChecked ? 1.0f : 0.0f);
    return isClicked;
}

void uiProgressBar(UiContext* ui, Str8 label, f32 fraction, f32 width)
{
    u32 id = uiMakeId(ui, label);
    UiRect rect = uiTakeLayoutRect(ui, width * ui->scale, UI_WIDGET_HEIGHT * ui->scale);
    fraction = fClamp(0.0f, fraction, 1.0f);
    f32 barHeight = fFloor(UI_PROGRESS_BAR_HEIGHT * ui->scale);
    UiRect bar = uiMakeRect(rect.x, rect.y + fFloor((rect.h - barHeight) * 0.5f), rect.w, barHeight);
    uiDrawWidgetBox(ui, bar, UI_COLOR_SLIDER_TRACK, 0);
    // NOTE: The whole bar cut at the fraction: a box as narrow as a small fraction would stick out of the rounded end.
    UiRect done = uiMakeRect(bar.x, bar.y, fFloor(bar.w * fraction), bar.h);
    uiPushClip(ui, done);
    uiDrawWidgetBox(ui, bar, UI_COLOR_FILL, 0);
    uiPopClip(ui);
    uiAddFrameWidget(ui, id, UiWidgetType_ProgressBar, label, rect, 0, fraction);
}

void uiLabelValue(UiContext* ui, Str8 label, Str8 value)
{
    UiRect rect = uiTakeLayoutRect(ui, 0.0f, UI_TREE_ROW_HEIGHT * ui->scale);
    f32 width = 0.0f;
    if (ui->text)
    {
        TextStyle style =
        {
            .font = ui->font,
            .size = UI_FONT_SIZE,
            .scale = ui->scale,
        };
        f32 textWidth = txtMeasureWidth(ui->text, value, &style);
        width = fCeil(textWidth);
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

b32 uiTreeRow(UiContext* ui, Str8 label, Str8 description, u32 depth, b32 isSelected, b32* isExpanded)
{
    UiRect rect = uiTakeLayoutRect(ui, 0.0f, UI_TREE_ROW_HEIGHT * ui->scale);
    u32 id = uiMakeId(ui, label);
    f32 inset = (UI_TREE_ROW_INSET + UI_TREE_ROW_INDENT * (f32)depth) * ui->scale;
    f32 markerWidth = UI_TREE_ROW_MARKER_WIDTH * ui->scale;
    f32 right = rect.x + rect.w;
    f32 markerX = rect.x + inset;
    UiRect markerRect = uiMakeRect(markerX, rect.y, fMax(fMin(markerWidth, right - markerX), 0.0f), rect.h);

    b32 isHovered = uiIsHovered(ui, id, rect);
    b32 isOverMarker = isExpanded && uiRectContains(markerRect, ui->input->mouse);
    b32 isClicked = uiClickRect(ui, id, isHovered && !isOverMarker);
    b32 isHot = uiIsHot(ui, id, isHovered);
    if (isHot || isSelected || ui->activeId == id)
    {
        uiDrawRect(ui, rect, isSelected ? UI_COLOR_SELECTION : uiGetWidgetColor(ui, id, isHot));
    }

    u32 toggleId = uiHash(Str8Lit("Expand"), id);
    b32 isToggleHot = 0;
    if (isExpanded)
    {
        b32 isToggleHovered = uiIsHovered(ui, toggleId, markerRect);
        b32 isToggleClicked = uiClickRect(ui, toggleId, isToggleHovered);
        if (isToggleClicked)
        {
            *isExpanded = !*isExpanded;
        }
        isToggleHot = uiIsHot(ui, toggleId, isToggleHovered);
        Str8 marker = *isExpanded ? Str8Lit("v") : Str8Lit(">");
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
        TextBox descriptionBox = uiMakeTextBox(descriptionRect);
        descriptionBox.maxLineCount = 1;
        descriptionBox.shouldTruncateToFit = 1;

        uiPushClip(ui, descriptionRect);
        txtDraw(ui->text, ui->list, uiGetClip(ui), description, &style, descriptionBox);
        uiPopClip(ui);
    }

    u32 flags = isHot ? UiWidgetFlag_Hot : 0;
    if (isExpanded && *isExpanded)
    {
        flags |= UiWidgetFlag_Open;
    }
    uiAddFrameWidget(ui, id, UiWidgetType_TreeRow, label, rect, flags, isSelected ? 1.0f : 0.0f);
    if (isExpanded)
    {
        u32 savedContainerId = ui->containerId;
        ui->containerId = id;
        uiAddFrameWidget(ui, toggleId, UiWidgetType_Button, Str8Lit("Expand"), markerRect,
            isToggleHot ? UiWidgetFlag_Hot : 0, *isExpanded ? 1.0f : 0.0f);
        ui->containerId = savedContainerId;
    }
    return isClicked;
}

b32 uiRegisterClickableRect(UiContext* ui, Str8 label, UiRect rect, b32* isHot)
{
    u32 id = uiMakeId(ui, label);
    b32 isHovered = uiIsHovered(ui, id, rect);
    b32 isClicked = uiClickRect(ui, id, isHovered);
    u32 flags = uiIsHot(ui, id, isHovered) ? UiWidgetFlag_Hot : 0;
    *isHot = flags != 0;
    uiAddFrameWidget(ui, id, UiWidgetType_Surface, label, rect, flags, 0.0f);
    return isClicked;
}

// Text fields. The field edits the caller's text (UiTextBuffer) in place. Every position is a byte offset at the start
// of a character.

static Str8 uiFieldGetText(UiTextBuffer* text)
{
    Str8 result =
    {
        .data = text->data,
        .size = text->size,
    };
    return result;
}

static uptr uiFieldGetSelectionStart(UiFocusedField* field)
{
    return field->caret < field->anchor ? field->caret : field->anchor;
}

static uptr uiFieldGetSelectionEnd(UiFocusedField* field)
{
    return field->caret > field->anchor ? field->caret : field->anchor;
}

static uptr uiFieldFindLineStart(UiTextBuffer* text, uptr at)
{
    while (at > 0 && text->data[at - 1] != '\n')
    {
        at -= 1;
    }
    return at;
}

static uptr uiFieldFindLineEnd(UiTextBuffer* text, uptr at)
{
    while (at < text->size && text->data[at] != '\n')
    {
        at += 1;
    }
    return at;
}

// NOTE: Moves the caret; without shift the selection collapses onto it.
static void uiFieldMoveCaret(UiFocusedField* field, uptr at, b32 isShiftDown)
{
    field->caret = at;
    if (!isShiftDown)
    {
        field->anchor = at;
    }
}

// NOTE: Returns 1 when there was a selection to delete.
static b32 uiFieldDeleteSelection(UiFocusedField* field, UiTextBuffer* text)
{
    uptr start = uiFieldGetSelectionStart(field);
    uptr end = uiFieldGetSelectionEnd(field);
    if (start == end)
    {
        return 0;
    }
    memmove(text->data + start, text->data + end, text->size - end);
    text->size -= end - start;
    field->caret = start;
    field->anchor = start;
    return 1;
}

static b32 uiFieldIsCharAllowed(u8 character, b32 isMultiline)
{
    if (character == '\n')
    {
        return isMultiline;
    }
    return character >= 0x20 && character != 0x7F;
}

// NOTE: Replaces the selection with src, minus control characters ('\n' stays in a multiline field) and what doesn't
// fit the capacity. The caret ends after the inserted text. Returns 1 when the text changed.
static b32 uiFieldInsert(UiFocusedField* field, UiTextBuffer* text, Str8 src, b32 isMultiline)
{
    b32 wasSelectionDeleted = uiFieldDeleteSelection(field, text);
    uptr roomSize = text->capacity - text->size;
    uptr insertedSize = 0;
    uptr srcEnd = 0;
    while (srcEnd < src.size)
    {
        // NOTE: Only characters of one byte are refused.
        uptr nextCharStart = srcEnd + 1;
        if (uiFieldIsCharAllowed(src.data[srcEnd], isMultiline))
        {
            nextCharStart = utf8GetNextCharStart(src, srcEnd);
            uptr charSize = nextCharStart - srcEnd;
            if (insertedSize + charSize > roomSize)
            {
                break;
            }
            insertedSize += charSize;
        }
        srcEnd = nextCharStart;
    }

    uptr at = field->caret;
    memmove(text->data + at + insertedSize, text->data + at, text->size - at);
    for (uptr i = 0; i < srcEnd; i += 1)
    {
        if (uiFieldIsCharAllowed(src.data[i], isMultiline))
        {
            text->data[at] = src.data[i];
            at += 1;
        }
    }
    text->size += insertedSize;
    field->caret = at;
    field->anchor = field->caret;
    return wasSelectionDeleted || insertedSize > 0;
}

void uiSetClipboard(UiContext* ui, Str8 text)
{
    Str8 cutText = utf8Cut(text, UI_MAX_CLIPBOARD_SIZE);
    if (cutText.size)
    {
        memcpy(ui->clipboard, cutText.data, cutText.size);
    }
    ui->clipboardSize = cutText.size;
}

Str8 uiGetCopiedText(UiContext* ui)
{
    Str8 copied = {0};
    if (ui->hasCopied)
    {
        copied.data = ui->clipboard;
        copied.size = ui->clipboardSize;
    }
    return copied;
}

// NOTE: AltGr arrives as Ctrl+Alt, so a shortcut is Ctrl without Alt, and AltGr letters still type.
static b32 uiIsShortcutKeyDown(SysInput* input)
{
    return sysGetKeyDown(input, Key_Ctrl) && !sysGetKeyDown(input, Key_Alt);
}

b32 uiWantsPaste(UiContext* ui, SysInput* input)
{
    return ui->field.id && uiIsShortcutKeyDown(input) && sysGetKeyPressCount(input, Key_V);
}

static TextStyle uiFieldMakeStyle(UiContext* ui)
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

static f32 uiFieldGetLineHeight(UiContext* ui)
{
    f32 height = 0.0f;
    if (ui->text)
    {
        TextStyle style = uiFieldMakeStyle(ui);
        TextBox box = {0};
        Vector2 size = txtDraw(ui->text, 0, uiGetClip(ui), Str8Lit(" "), &style, box);
        height = size.y;
    }
    if (height <= 0.0f)
    {
        height = UI_FONT_SIZE * ui->scale;
    }
    return height;
}

static f32 uiFieldGetStarWidth(UiContext* ui)
{
    TextStyle style = uiFieldMakeStyle(ui);
    return txtMeasureWidth(ui->text, Str8Lit("*"), &style);
}

// NOTE: Pixels from the start of the line at lineStart to the caret before character at. A password is one star per
// character.
static f32 uiFieldGetCaretX(UiContext* ui, UiTextBuffer* text, uptr lineStart, uptr at, b32 isPassword)
{
    if (!ui->text)
    {
        return 0.0f;
    }
    Str8 before =
    {
        .data = text->data + lineStart,
        .size = at - lineStart,
    };
    if (isPassword)
    {
        return (f32)utf8GetLength(before) * uiFieldGetStarWidth(ui);
    }
    TextStyle style = uiFieldMakeStyle(ui);
    return txtMeasureWidth(ui->text, before, &style);
}

// NOTE: The caret position on the line at lineStart nearest x. Caret x grows with the offset, so a binary search keeps
// x(low) <= x < x(high) until they are neighbors, then takes the nearer one.
static uptr uiFieldHitLine(UiContext* ui, UiTextBuffer* text, uptr lineStart, f32 x, b32 isPassword)
{
    uptr low = lineStart;
    uptr high = uiFieldFindLineEnd(text, lineStart);
    f32 lineWidth = uiFieldGetCaretX(ui, text, lineStart, high, isPassword);
    if (lineWidth <= x)
    {
        return high;
    }
    Str8 characters = uiFieldGetText(text);
    while (low < high)
    {
        uptr lowEnd = utf8GetNextCharStart(characters, low);
        if (lowEnd >= high)
        {
            break;
        }
        uptr middle = utf8GetCharStart(characters, low + (high - low) / 2);
        middle = middle > low ? middle : lowEnd;
        f32 middleX = uiFieldGetCaretX(ui, text, lineStart, middle, isPassword);
        if (middleX <= x)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    f32 distanceToLow = x - uiFieldGetCaretX(ui, text, lineStart, low, isPassword);
    f32 distanceToHigh = uiFieldGetCaretX(ui, text, lineStart, high, isPassword) - x;
    return distanceToLow <= distanceToHigh ? low : high;
}

// NOTE: The caret position under a point given from the text's top-left.
static uptr uiFieldHit(UiContext* ui, UiTextBuffer* text, f32 x, f32 y, f32 lineHeight, b32 isPassword)
{
    uptr lineStart = 0;
    while (y >= lineHeight)
    {
        uptr lineEnd = uiFieldFindLineEnd(text, lineStart);
        if (lineEnd == text->size)
        {
            break;
        }
        lineStart = lineEnd + 1;
        y -= lineHeight;
    }
    return uiFieldHitLine(ui, text, lineStart, x, isPassword);
}

// NOTE: The caret position on the line above the caret, nearest the caret's x; the text's start on the first line.
static uptr uiFieldFindCaretAbove(UiContext* ui, UiTextBuffer* text)
{
    uptr caret = ui->field.caret;
    uptr lineStart = uiFieldFindLineStart(text, caret);
    if (lineStart == 0)
    {
        return 0;
    }
    f32 x = uiFieldGetCaretX(ui, text, lineStart, caret, 0);
    uptr lineAboveStart = uiFieldFindLineStart(text, lineStart - 1);
    return uiFieldHitLine(ui, text, lineAboveStart, x, 0);
}

// NOTE: The caret position on the line below the caret, nearest the caret's x; the text's end on the last line.
static uptr uiFieldFindCaretBelow(UiContext* ui, UiTextBuffer* text)
{
    uptr caret = ui->field.caret;
    uptr lineEnd = uiFieldFindLineEnd(text, caret);
    if (lineEnd == text->size)
    {
        return text->size;
    }
    uptr lineStart = uiFieldFindLineStart(text, caret);
    f32 x = uiFieldGetCaretX(ui, text, lineStart, caret, 0);
    return uiFieldHitLine(ui, text, lineEnd + 1, x, 0);
}

// NOTE: The focused field's keyboard: typing, shortcuts, editing and caret keys. Returns 1 when the text changed.
static b32 uiFieldHandleKeys(UiContext* ui, UiTextBuffer* text, b32 isMultiline, b32 isPassword)
{
    UiFocusedField* field = &ui->field;
    SysInput* input = ui->input;
    b32 isShiftDown = sysGetKeyDown(input, Key_Shift);
    b32 isCtrlDown = uiIsShortcutKeyDown(input);
    b32 isEdited = 0;
    if (sysGetKeyPressCount(ui->input, Key_Escape))
    {
        field->id = 0;
        return 0;
    }

    Str8 typed =
    {
        .data = input->text,
        .size = input->textSize,
    };
    if (typed.size > 0)
    {
        isEdited |= uiFieldInsert(field, text, typed, isMultiline);
    }

    if (isCtrlDown && sysGetKeyPressCount(ui->input, Key_A))
    {
        field->anchor = 0;
        field->caret = text->size;
    }

    uptr selectionSize = uiFieldGetSelectionEnd(field) - uiFieldGetSelectionStart(field);
    // NOTE: Nothing is copied or cut that the clipboard can't hold whole, so a cut never loses text.
    b32 canCopy = selectionSize > 0 && selectionSize <= UI_MAX_CLIPBOARD_SIZE && !isPassword;
    b32 isCut = isCtrlDown && sysGetKeyPressCount(ui->input, Key_X);
    b32 isCopy = isCtrlDown && sysGetKeyPressCount(ui->input, Key_C);
    if ((isCopy || isCut) && canCopy)
    {
        uptr start = uiFieldGetSelectionStart(field);
        Str8 selection =
        {
            .data = text->data + start,
            .size = uiFieldGetSelectionEnd(field) - start,
        };
        uiSetClipboard(ui, selection);
        ui->hasCopied = 1;
        if (isCut)
        {
            isEdited |= uiFieldDeleteSelection(field, text);
        }
    }

    if (isCtrlDown && sysGetKeyPressCount(ui->input, Key_V))
    {
        Str8 clipboard =
        {
            .data = ui->clipboard,
            .size = ui->clipboardSize,
        };
        isEdited |= uiFieldInsert(field, text, clipboard, isMultiline);
    }

    if (isMultiline)
    {
        for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Enter); i += 1)
        {
            isEdited |= uiFieldInsert(field, text, Str8Lit("\n"), isMultiline);
        }
    }

    for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Backspace); i += 1)
    {
        // NOTE: Without a selection, select the character before the caret, then delete the selection.
        if (field->caret == field->anchor && field->caret > 0)
        {
            field->anchor = utf8GetCharStart(uiFieldGetText(text), field->caret - 1);
        }
        isEdited |= uiFieldDeleteSelection(field, text);
    }

    for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Delete); i += 1)
    {
        if (field->caret == field->anchor && field->caret < text->size)
        {
            field->anchor = utf8GetNextCharStart(uiFieldGetText(text), field->caret);
        }
        isEdited |= uiFieldDeleteSelection(field, text);
    }

    for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Left); i += 1)
    {
        // NOTE: Without shift, a selection collapses to its end on that side first.
        if (!isShiftDown && field->caret != field->anchor)
        {
            uiFieldMoveCaret(field, uiFieldGetSelectionStart(field), 0);
        }
        else if (field->caret > 0)
        {
            uptr previousCharStart = utf8GetCharStart(uiFieldGetText(text), field->caret - 1);
            uiFieldMoveCaret(field, previousCharStart, isShiftDown);
        }
    }
    for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Right); i += 1)
    {
        if (!isShiftDown && field->caret != field->anchor)
        {
            uiFieldMoveCaret(field, uiFieldGetSelectionEnd(field), 0);
        }
        else if (field->caret < text->size)
        {
            uptr nextCharStart = utf8GetNextCharStart(uiFieldGetText(text), field->caret);
            uiFieldMoveCaret(field, nextCharStart, isShiftDown);
        }
    }

    if (sysGetKeyPressCount(ui->input, Key_Home))
    {
        uptr lineStart = uiFieldFindLineStart(text, field->caret);
        uiFieldMoveCaret(field, lineStart, isShiftDown);
    }
    if (sysGetKeyPressCount(ui->input, Key_End))
    {
        uptr lineEnd = uiFieldFindLineEnd(text, field->caret);
        uiFieldMoveCaret(field, lineEnd, isShiftDown);
    }

    if (isMultiline)
    {
        for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Up); i += 1)
        {
            uptr caretAbove = uiFieldFindCaretAbove(ui, text);
            uiFieldMoveCaret(field, caretAbove, isShiftDown);
        }
        for (u32 i = 0; i < sysGetKeyPressCount(ui->input, Key_Down); i += 1)
        {
            uptr caretBelow = uiFieldFindCaretBelow(ui, text);
            uiFieldMoveCaret(field, caretBelow, isShiftDown);
        }
    }
    return isEdited;
}

b32 uiTextField(UiContext* ui, Str8 label, UiTextBuffer* text, u32 flags, f32 width, f32 height)
{
    b32 isMultiline = (flags & UiTextFlag_Multiline) != 0;
    b32 isPassword = (flags & UiTextFlag_Password) != 0;
    Assert(!(isMultiline && isPassword));
    Assert(text->size <= text->capacity);
    UiFocusedField* field = &ui->field;
    u32 id = uiMakeId(ui, label);
    f32 fieldHeight = UI_WIDGET_HEIGHT * ui->scale;
    if (height > 0.0f)
    {
        fieldHeight = height * ui->scale;
    }
    UiRect rect = uiTakeLayoutRect(ui, width * ui->scale, fieldHeight);

    f32 paddingPixels = UI_SPACING * ui->scale;
    f32 lineHeight = uiFieldGetLineHeight(ui);
    // NOTE: The view is where text shows: inside the paddings, and for one line the whole height, centered.
    UiRect view = uiMakeRect(rect.x + paddingPixels, rect.y, fMax(rect.w - 2.0f * paddingPixels, 0.0f), rect.h);
    f32 textTop = rect.y + fFloor((rect.h - lineHeight) * 0.5f);
    if (isMultiline)
    {
        view.y += paddingPixels;
        view.h = fMax(rect.h - 2.0f * paddingPixels, 0.0f);
        textTop = view.y;
    }

    SysInput* input = ui->input;
    b32 isHovered = uiIsHovered(ui, id, rect);
    u32 oldFocusedId = field->id;
    uptr oldCaret = field->caret;
    uptr oldAnchor = field->anchor;

    // NOTE: A press on the field focuses it; a press anywhere else unfocuses it.
    b32 isShiftDown = sysGetKeyDown(input, Key_Shift);
    if (isHovered && uiIsPressed(ui) && !ui->activeId)
    {
        uiSetActive(ui, id);
        if (field->id != id)
        {
            field->id = id;
            field->caret = 0;
            field->anchor = 0;
            field->scroll = MakeVector2(0.0f, 0.0f);
            isShiftDown = 0;
        }
    }
    else if (field->id == id && uiIsPressed(ui) && !isHovered)
    {
        field->id = 0;
    }

    b32 isEdited = 0;
    if (field->id == id)
    {
        field->wasSeen = 1;
        // NOTE: The caller may have changed the text since last frame.
        Str8 characters = uiFieldGetText(text);
        uptr caret = field->caret < text->size ? field->caret : text->size;
        uptr anchor = field->anchor < text->size ? field->anchor : text->size;
        field->caret = utf8GetCharStart(characters, caret);
        field->anchor = utf8GetCharStart(characters, anchor);
        if (ui->activeId == id)
        {
            // NOTE: The press puts the caret under the mouse and, without shift, the anchor too; dragging moves only the
            // caret, which selects.
            f32 x = input->mouse.x - view.x + field->scroll.x;
            f32 y = input->mouse.y - textTop + field->scroll.y;
            field->caret = uiFieldHit(ui, text, x, y, lineHeight, isPassword);
            if (uiIsPressed(ui) && !isShiftDown)
            {
                field->anchor = field->caret;
            }
        }
        isEdited = uiFieldHandleKeys(ui, text, isMultiline, isPassword);
    }

    b32 isFocused = field->id == id;
    f32 caretWidth = fMax(fFloor(ui->scale), 1.0f);
    f32 caretX = 0.0f;
    f32 caretY = 0.0f;
    Vector2 scroll = {0};

    if (isFocused)
    {
        // NOTE: Scroll just enough to keep the caret in view.
        uptr lineStart = uiFieldFindLineStart(text, field->caret);
        caretX = uiFieldGetCaretX(ui, text, lineStart, field->caret, isPassword);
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
        if (caretX + caretWidth > scroll.x + view.w)
        {
            scroll.x = caretX + caretWidth - view.w;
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
        if (!isMultiline)
        {
            scroll.y = 0.0f;
        }
        field->scroll = scroll;
    }

    b32 isHot = uiIsHot(ui, id, isHovered);
    u32 frameColor = UI_COLOR_BORDER;
    if (isHot)
    {
        frameColor = UI_COLOR_BORDER_HOT;
    }
    if (isFocused)
    {
        frameColor = UI_COLOR_ACTIVE;
    }
    uiDrawWidgetBox(ui, rect, UI_COLOR_FIELD, frameColor);

    f32 originX = view.x - scroll.x;
    f32 originY = textTop - scroll.y;
    uiPushClip(ui, view);
    if (isFocused && field->caret != field->anchor)
    {
        // NOTE: One rect per line the selection touches.
        uptr start = uiFieldGetSelectionStart(field);
        uptr end = uiFieldGetSelectionEnd(field);
        uptr lineStart = 0;
        f32 y = originY;
        for (;;)
        {
            uptr lineEnd = uiFieldFindLineEnd(text, lineStart);
            if (start <= lineEnd && end >= lineStart)
            {
                uptr from = start > lineStart ? start : lineStart;
                uptr to = end < lineEnd ? end : lineEnd;
                f32 x0 = uiFieldGetCaretX(ui, text, lineStart, from, isPassword);
                f32 x1 = uiFieldGetCaretX(ui, text, lineStart, to, isPassword);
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
        TextStyle style = uiFieldMakeStyle(ui);
        TextBox box =
        {
            .x = originX,
            .y = originY,
            .w = view.w,
            .h = view.h,
        };
        Str8 shownText = uiFieldGetText(text);
        if (isPassword)
        {
            // NOTE: Stars in chunks from a fixed string, so a long secret needs no buffer.
            Str8 stars = Str8Lit("****************************************************************");
            f32 starWidth = uiFieldGetStarWidth(ui);
            uptr remainingLength = utf8GetLength(shownText);
            while (remainingLength > 0)
            {
                Str8 chunk = stars;
                if (chunk.size > remainingLength)
                {
                    chunk.size = remainingLength;
                }
                txtDraw(ui->text, ui->list, uiGetClip(ui), chunk, &style, box);
                box.x += (f32)chunk.size * starWidth;
                remainingLength -= chunk.size;
            }
        }
        else
        {
            txtDraw(ui->text, ui->list, uiGetClip(ui), shownText, &style, box);
        }
    }
    if (isFocused)
    {
        uiDrawRect(ui, uiMakeRect(fFloor(originX + caretX), originY + caretY, caretWidth, lineHeight), UI_COLOR_TEXT);
    }
    uiPopClip(ui);

    u32 widgetFlags = 0;
    if (isHot)
    {
        widgetFlags |= UiWidgetFlag_Hot;
    }
    if (isFocused)
    {
        widgetFlags |= UiWidgetFlag_Focused;
    }
    UiWidget* widget = uiAddFrameWidget(ui, id, UiWidgetType_TextField, label, rect, widgetFlags, 0.0f);
    if (widget)
    {
        // NOTE: Only the frame's widget list uses the string buffer, so a full buffer empties the dump's text, not the
        // field.
        Str8 dumpedText = uiFieldGetText(text);
        if (isPassword)
        {
            uptr starCount = utf8GetLength(dumpedText);
            widget->text = uidbgPushFrameStars(ui, starCount);
        }
        else
        {
            widget->text = uidbgPushFrameString(ui, dumpedText);
        }
    }
    if (isEdited || field->id != oldFocusedId || field->caret != oldCaret || field->anchor != oldAnchor)
    {
        ui->hasChanged = 1;
    }
    return isEdited;
}

#undef MM_SCOPE_NAME
