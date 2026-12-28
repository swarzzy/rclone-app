#pragma once

// Ui.c's own types and helpers, shared only with UiDebug.c and UiScript.c (the test channel reads the frame's widget
// list) and the unit tests. App code uses Ui.h. All text here is UTF-32.

#include "Ui.h"

#define UI_MAX_WIDGETS 1024
#define UI_MAX_FRAME_STRING_CHARS 8192
#define UI_MAX_DEPTH 32
#define UI_MAX_POPUP_ITEMS 64
#define UI_MAX_POPUP_LABEL_CHARS 2048
#define UI_MAX_CLIPBOARD 16384 // NOTE: Characters.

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
    UiWidgetType_Item,
    UiWidgetType_Window,
    UiWidgetType_Modal,
    UiWidgetType_Tab,
    UiWidgetType_Splitter,
    UiWidgetType_TreeRow,
    UiWidgetType_Surface,
    UiWidgetType_Value,
    UiWidgetType_Checkbox,
    UiWidgetType_ProgressBar,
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
    u32 parentId; // NOTE: Id of the innermost widget container, 0 at the top level.
    UiWidgetType type;
    u32 flags;
    Str32 label; // NOTE: Points into the frame's string buffer, so it outlives the caller's string.
    UiRect rect;
    UiRect visible; // NOTE: rect cut by the clip rects around it.
    // NOTE: Slider value, scroll offset in pixels, selected dropdown index, an icon's UiSprite, text width, 1 for a
    // checked checkbox or selected item, or a progress bar's fraction.
    f32 value;
    Str32 text; // NOTE: A field's text or a label/value row's value, copied into the frame.
} UiWidget;

typedef struct UiLayout
{
    UiRect rect;
    f32 x; // NOTE: Where the next widget goes.
    f32 y;
    b32 isRow;
    f32 rowHeight;
    u32 savedContainerId;
} UiLayout;

typedef struct UiScrollFrame
{
    u32 id;
    UiScroll* scroll;
    UiRect rect;
    f32 contentTop;
    f32 padding;
    u32 savedContainerId; // NOTE: ui->containerId before this scrollview began, restored at its end.
} UiScrollFrame;

// NOTE: The open list of a dropdown. Only one can be open. It is drawn in uiEnd, after everything else, so it sits on
// top of the widgets below it and outside any scrollview's clip. While it is open it takes all clicks: a click outside
// closes it.
typedef struct UiPopup
{
    u32 ownerId; // NOTE: The dropdown whose list is open, 0 when none is.
    b32 wasOwnerSeen; // NOTE: The owner ran this frame; if not, the popup closes.
    UiRect rect;
    UiItem items[UI_MAX_POPUP_ITEMS]; // NOTE: Copies, labels in labelChars: the caller's array may be gone by uiEnd.
    u32 itemCount;
    u32 labelChars[UI_MAX_POPUP_LABEL_CHARS];
    uptr labelCharCount;
    u32 selectedIndex;
    i32 hoveredIndex;
} UiPopup;

typedef struct UiFrameWidgets
{
    UiWidget widgets[UI_MAX_WIDGETS];
    u32 count;
    u32 strings[UI_MAX_FRAME_STRING_CHARS]; // NOTE: The frame's string buffer: the widgets' labels and texts.
    uptr stringCount;
} UiFrameWidgets;

// NOTE: The text field that has the keyboard.
typedef struct UiFocusedField
{
    u32 id; // NOTE: 0 when no field has the focus.
    b32 wasSeen; // NOTE: It ran this frame; if not, it loses the focus.
    uptr caret; // NOTE: Character indices. The selection is between the anchor (where it started) and the caret.
    uptr anchor;
    Vector2 scroll; // NOTE: Pixels the text is scrolled by, to keep the caret in view.
} UiFocusedField;

// NOTE: A zeroed UiContext is ready to use.
struct UiContext
{
    SysInput* input;
    SysInput* modalInput;
    SysInput backgroundInput;
    b32 wasModalFrame;
    DrawList* list;
    TextContext* text; // NOTE: 0 draws no text.
    TextFont* font; // NOTE: For widget labels; 0 draws none.
    f32 scale;
    u32 frame;
    b32 hasChanged; // NOTE: Some widget changed state this frame, so the caller should run another update to show it.

    u32 activeId;
    b32 wasActiveSeen;
    Vector2 dragOffset;
    f32 grabOffset; // NOTE: Where in the scrollbar thumb the drag started.
    u32 wheelTargetId; // NOTE: The innermost scrollview under the mouse last frame; it takes the wheel.
    u32 nextWheelTargetId;
    UiPopup popup;

    UiFocusedField field;
    u32 clipboard[UI_MAX_CLIPBOARD]; // NOTE: UTF-32.
    uptr clipboardLength;
    b32 hasCopied; // NOTE: A field copied into the clipboard this frame, so the app puts it on the OS clipboard.

    u32 ids[UI_MAX_DEPTH];
    u32 idCount;
    u32 containerId; // NOTE: The parent of new widget records.
    UiLayout layouts[UI_MAX_DEPTH];
    u32 layoutCount;
    UiRect splitBottomRect;
    UiRect windowGripRect;
    DrawRect clips[UI_MAX_DEPTH];
    u32 clipCount;
    UiScrollFrame scrolls[UI_MAX_DEPTH];
    u32 scrollCount;

    // NOTE: Two frames: the one being built and the last finished one, which scripted input aims at.
    UiFrameWidgets frames[2];
    UiFrameWidgets* current;
    UiFrameWidgets* last;
};

u32 uiHash(Str32 data, u32 seed);

// The test channel (UiDebug.c): the frame's widget list keeps copies of the widgets' strings, and scripts look widgets
// up in the last finished frame.

// NOTE: Copies text into the current frame's string buffer, so it outlives the caller's. Empty when the buffer is full.
Str32 uidbgPushFrameString(UiContext* ui, Str32 text);
// NOTE: count stars in the current frame's string buffer: what a password field shows. Empty when the buffer is full.
Str32 uidbgPushFrameStars(UiContext* ui, uptr count);
// NOTE: The last finished frame's widget with this id. 0 when none.
const UiWidget* uidbgFindWidget(UiContext* ui, u32 id);
const char* uidbgGetWidgetTypeName(UiWidgetType type);
