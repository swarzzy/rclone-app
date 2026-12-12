#pragma once

// Ui.c's own types and helpers, shared only with UiScript.c (the test channel reads the widget records) and the unit
// tests. App code uses Ui.h.

#include "Ui.h"

#define UI_MAX_WIDGETS 1024
#define UI_MAX_LABEL_BYTES Kilobytes(32)
#define UI_MAX_DEPTH 32
#define UI_MAX_POPUP_ITEMS 64
#define UI_MAX_CLIPBOARD Kilobytes(64)
#define UI_MAX_FIELD_CHARS 16384 // NOTE: Also the largest text field capacity in bytes, so its text always fits.

typedef struct UiRect
{
    f32 x;
    f32 y;
    f32 w;
    f32 h;
} UiRect;

typedef enum UiWidgetType
{
    UiWidgetType_Button,
    UiWidgetType_Icon,
    UiWidgetType_Slider,
    UiWidgetType_Dropdown,
    UiWidgetType_DropdownItem,
    UiWidgetType_Scroll,
    UiWidgetType_Scrollbar,
    UiWidgetType_Text,
    UiWidgetType_TextField,
    UiWidgetType_Count
} UiWidgetType;

typedef enum UiWidgetFlag
{
    UiWidgetFlag_Hot = 1 << 0, // NOTE: Under the mouse and able to take a click.
    UiWidgetFlag_Active = 1 << 1, // NOTE: Held: pressed and not yet released.
    UiWidgetFlag_Open = 1 << 2, // NOTE: A dropdown with its list showing.
    UiWidgetFlag_Hidden = 1 << 3, // NOTE: Clipped away entirely, so it can't be clicked.
    UiWidgetFlag_Focused = 1 << 4, // NOTE: A text field taking the keyboard.
} UiWidgetFlag;

// NOTE: One per widget per frame, for hit-testing scripted input and for the test dump.
typedef struct UiWidget
{
    u32 id;
    u32 parent; // NOTE: Id of the innermost scrollview or dropdown around it, 0 at the top level.
    UiWidgetType type;
    u32 flags;
    Str8 label; // NOTE: Points into the frame's string buffer, so it outlives the caller's string.
    UiRect rect;
    UiRect visible; // NOTE: rect cut by the clip rects around it.
    f32 value; // NOTE: Slider value, scroll offset in pixels, selected dropdown index, icon texture, or text width.
    Str8 text; // NOTE: A text field's text (stars for a password), in the frame's string buffer.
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
    u32 container; // NOTE: ui->container before this scrollview began, restored at its end.
} UiScrollFrame;

// NOTE: The open list of a dropdown. Only one can be open. It is drawn in uiEnd, after everything else, so it sits on
// top of the widgets below it and outside any scrollview's clip. While it is open it takes all clicks: a click outside
// closes it.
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
    u8 labels[UI_MAX_LABEL_BYTES]; // NOTE: The frame's string buffer: the widgets' labels and texts.
    uptr labelBytes;
} UiFrameWidgets;

// NOTE: The text field that has the keyboard. Its text is edited as UTF-32 here, by character index, and encoded back
// into the caller's UTF-8 buffer when it changed.
typedef struct UiFocusedField
{
    u32 id; // NOTE: 0 when no field has the focus.
    b32 seen; // NOTE: It ran this frame; if not, it loses the focus.
    u32 chars[UI_MAX_FIELD_CHARS]; // NOTE: Decoded from the caller's buffer every frame.
    u32 charCount;
    uptr byteCount; // NOTE: The text's size as UTF-8, checked against the caller's capacity.
    u32 caret; // NOTE: Character indices. The selection is between the anchor (where it started) and the caret.
    u32 anchor;
    Vector2 scroll; // NOTE: Pixels the text is scrolled by, to keep the caret in view.
} UiFocusedField;

// NOTE: A zeroed UiContext is ready to use.
struct UiContext
{
    SysInput* input;
    DrawList* list;
    TextContext* text; // NOTE: 0 draws no text.
    TextFont* font; // NOTE: For widget labels; 0 draws none.
    f32 scale;
    u32 frame;
    b32 changed; // NOTE: Some widget changed state this frame, so the caller should run another update to show it.

    u32 active;
    b32 activeSeen;
    f32 grab; // NOTE: Where in the scrollbar thumb the drag started.
    u32 wheelTarget; // NOTE: The innermost scrollview under the mouse last frame; it takes the wheel.
    u32 wheelTargetNext;
    UiPopup popup;

    UiFocusedField field;
    u8 clipboard[UI_MAX_CLIPBOARD];
    uptr clipboardSize;
    b32 copied; // NOTE: A field copied into the clipboard this frame, so the app puts it on the OS clipboard.

    u32 ids[UI_MAX_DEPTH];
    u32 idCount;
    u32 container; // NOTE: The scrollview or dropdown that new widgets are inside; their parent.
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
};

u32 uiHash(Str8 data, u32 seed);
const char* uiWidgetTypeName(UiWidgetType type);

// NOTE: The last finished frame's widget with this id. 0 when none.
const UiWidget* uiFindWidget(UiContext* ui, u32 id);
