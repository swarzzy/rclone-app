#pragma once

// Immediate-mode UI. A widget is a function call that lays itself out, draws, and returns what happened:
//
//     uiBegin(&ui, input, &list);
//     if (uiButton(&ui, Str8Lit("Sync"), 0)) { ... }
//     uiSlider(&ui, Str8Lit("Bandwidth"), &limit, 0.0f, 100.0f, 200);
//     uiEnd(&ui);
//
// IDs hash the label with the ID stack (uiPushId, and every scrollview or dropdown pushes its own), so a label
// must be unique within its scope. There is no text rendering yet: labels name widgets for IDs and the test dump,
// and widgets draw a placeholder bar where the text will go.
//
// Sizes passed in are 96-DPI units, scaled by the input's dpiScale. A width of 0 fills the space left in the row
// or column; a scrollview height of 0 fills the window's height that is left. Rects stored and dumped are window pixels.

#include "Base.h"
#include "Maths.h"
#include "Platform.h"
#include "Renderer.h"

#define UI_MAX_WIDGETS 1024
#define UI_MAX_LABEL_BYTES Kilobytes(32)
#define UI_MAX_DEPTH 32
#define UI_MAX_POPUP_ITEMS 64

typedef struct UiRect
{
    f32 x;
    f32 y;
    f32 w;
    f32 h;
} UiRect;

// NOTE: A texture from rCreateTexture and its size in pixels at 96 DPI. A zeroed icon is "no icon".
typedef struct UiIcon
{
    u32 texture;
    u32 width;
    u32 height;
} UiIcon;

typedef struct UiItem
{
    Str8 label;
    UiIcon icon;
} UiItem;

// NOTE: Owned by the caller, one per scrollview, zeroed to start at the top.
typedef struct UiScroll
{
    f32 offset; // NOTE: Pixels scrolled down from the top.
    f32 contentHeight; // NOTE: Pixels, measured last frame.
} UiScroll;

typedef enum UiWidgetType
{
    UiWidgetType_Button,
    UiWidgetType_Icon,
    UiWidgetType_Slider,
    UiWidgetType_Dropdown,
    UiWidgetType_DropdownItem,
    UiWidgetType_Scroll,
    UiWidgetType_Scrollbar,
    UiWidgetType_Count
} UiWidgetType;

typedef enum UiWidgetFlag
{
    UiWidgetFlag_Hot = 1 << 0, // NOTE: Under the mouse and able to take a click.
    UiWidgetFlag_Active = 1 << 1, // NOTE: Held: pressed and not yet released.
    UiWidgetFlag_Open = 1 << 2, // NOTE: A dropdown with its list showing.
    UiWidgetFlag_Hidden = 1 << 3, // NOTE: Clipped away entirely, so it can't be clicked.
} UiWidgetFlag;

// NOTE: One per widget per frame, for hit-testing scripted input and for the test dump.
typedef struct UiWidget
{
    u32 id;
    u32 parent; // NOTE: The enclosing scrollview or dropdown, 0 at the top level.
    UiWidgetType type;
    u32 flags;
    Str8 label; // NOTE: Points into the frame's label buffer, so it outlives the caller's string.
    UiRect rect;
    UiRect visible; // NOTE: rect cut by the clip rects around it.
    f32 value; // NOTE: Slider value, scroll offset in pixels, selected dropdown index, or icon texture.
} UiWidget;

typedef struct UiLayout
{
    UiRect rect;
    f32 x; // NOTE: Where the next widget goes.
    f32 y;
    b32 row;
    f32 rowHeight;
} UiLayout;

typedef struct UiScrollFrame
{
    u32 id;
    UiScroll* scroll;
    UiRect rect;
    f32 contentTop;
} UiScrollFrame;

typedef struct UiPopup
{
    u32 owner; // NOTE: The dropdown whose list is open, 0 when none is.
    b32 ownerSeen; // NOTE: The owner ran this frame; if not, the popup closes.
    UiRect rect;
    UiItem items[UI_MAX_POPUP_ITEMS]; // NOTE: Copies, labels in the frame's label buffer: the caller's array may be gone by uiEnd.
    u32 itemCount;
    u32 selected;
    i32 hovered;
} UiPopup;

typedef struct UiFrameWidgets
{
    UiWidget widgets[UI_MAX_WIDGETS];
    u32 count;
    u8 labels[UI_MAX_LABEL_BYTES];
    uptr labelBytes;
} UiFrameWidgets;

// NOTE: A zeroed UiContext is ready to use.
typedef struct UiContext
{
    PlatformInput* input;
    DrawList* list;
    f32 scale;
    u32 frame;
    b32 changed; // NOTE: Some widget changed state this frame, so the caller should run another update to show it.

    u32 active;
    b32 activeSeen;
    f32 grab; // NOTE: Where in the scrollbar thumb the drag started.
    u32 wheelTarget; // NOTE: The innermost scrollview under the mouse last frame; it takes the wheel.
    u32 wheelTargetNext;
    UiPopup popup;

    u32 ids[UI_MAX_DEPTH];
    u32 idCount;
    UiLayout layouts[UI_MAX_DEPTH];
    u32 layoutCount;
    DrawRect clips[UI_MAX_DEPTH];
    u32 clipCount;
    UiScrollFrame scrolls[UI_MAX_DEPTH];
    u32 scrollCount;

    // NOTE: Two frames: the one being built and the last finished one, which scripted input aims at.
    UiFrameWidgets frames[2];
    UiFrameWidgets* current;
    UiFrameWidgets* last;
} UiContext;

u32 uiHash(Str8 data, u32 seed);
const char* uiWidgetTypeName(UiWidgetType type);

void uiBegin(UiContext* ui, PlatformInput* input, DrawList* list);
// NOTE: Returns ui->changed: run one more update so what the widgets changed gets drawn.
b32 uiEnd(UiContext* ui);

void uiPushId(UiContext* ui, Str8 label);
// NOTE: For widgets made in a loop: the index makes their labels unique.
void uiPushIndex(UiContext* ui, u32 index);
void uiPopId(UiContext* ui);
void uiBeginRow(UiContext* ui);
void uiEndRow(UiContext* ui);

b32 uiButton(UiContext* ui, Str8 label, f32 width);
b32 uiIconButton(UiContext* ui, Str8 label, UiIcon icon, f32 width);
void uiIcon(UiContext* ui, Str8 label, UiIcon icon);
// NOTE: Returns 1 when the value changed. Clicking the track jumps there, then drags.
b32 uiSlider(UiContext* ui, Str8 label, f32* value, f32 min, f32 max, f32 width);
// NOTE: Returns 1 when the user picked a different item.
b32 uiDropdown(UiContext* ui, Str8 label, const UiItem* items, u32 itemCount, u32* selected, f32 width);
void uiBeginScroll(UiContext* ui, Str8 label, UiScroll* scroll, f32 width, f32 height);
void uiEndScroll(UiContext* ui);

// NOTE: The last finished frame's widget with this id, or the first one with this label. 0 when none.
const UiWidget* uiFindWidget(UiContext* ui, u32 id, Str8 label);
