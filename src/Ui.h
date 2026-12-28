#pragma once

// UI framework. Keep this comment current: a UI change updates it in the same PR.
//
// ARCHITECTURE
// Immediate mode, like Dear ImGui. No widget objects: every update the app calls widget functions; each lays itself
// out, draws into the DrawList and returns what the user did. The app owns all state it cares about (values,
// selection, UiScroll); UiContext keeps only interaction state (which widget is held, which popup is open) and the
// widget records of the last two frames. Each record keeps its parent: the innermost widget container around it
// (ui->containerId), which the test channel's "Files/Open" paths walk.
//
//     Ui.h          this API, for app code
//     UiInternal.h  UiContext and the widget records, only for Ui.c, UiDebug.c, UiScript.c and the tests
//     UiDebug.c     the test channel's side of the UI: string copies for the widget records, lookups (uidbg prefix)
//     UiScript.h    the test channel: scripted input, checks, the widget dump (commands and format there)
//
// All UI text is UTF-32 (Str32, Str32Lit): labels, text fields, the clipboard, the test script's commands. UTF-8 only
// where text leaves for the OS or a file: the app's clipboard sync and shot paths, the script file as read (decoded
// once in uiScriptCreate) and its dump.
//
// USAGE
// One frame per update, between uiBegin and uiEnd. uiEnd returns 1 when a widget changed state: run one more update,
// so the change gets drawn.
//
//     UiContext* ui = uiCreate(&permanentStack, text, font);      // once; text and font from Text.h
//
//     uiBegin(ui, input, &list);                                   // every update
//     uiBeginRow(ui);
//     b32 isSyncClicked = uiButton(ui, Str32Lit("Sync"), 0);
//     if (isSyncClicked) { startSync(); }
//     uiSlider(ui, Str32Lit("Bandwidth"), &limit, 0.0f, 100.0f, 200);
//     uiTextField(ui, Str32Lit("Bucket"), &bucket, 0, 300, 0);      // bucket: UiTextBuffer over the caller's u32s
//     uiEndRow(ui);
//     uiBeginScroll(ui, Str32Lit("Files"), &filesScroll, 0, 0, 6.0f);
//     for (u32 i = 0; i < fileCount; i += 1)
//     {
//         uiPushIndex(ui, i);                                      // same label in a loop: the index tells them apart
//         uiIconButton(ui, Str32Lit("Open"), fileIcon, 0);
//         uiPopId(ui);
//     }
//     uiEndScroll(ui);
//     b32 shouldRedraw = uiEnd(ui);
//
// IDS
// A widget's id is its label hashed (FNV-1a) with the id on top of the ID stack. uiPushIndex, every scrollview and
// every dropdown push one, so a label must be unique only within its scope. Ids are how the UI recognizes a widget
// across frames, so a label that changes between frames is a new widget.
//
// LAYOUT
// Widgets flow down a column; uiBeginRow/uiEndRow lay them left to right. Sizes are 96-DPI units, scaled by the input's
// dpiScale. Width 0 fills what is left of the row or column; a scrollview height of 0 fills the window height left.
// Stored and dumped rects are window pixels.
// - Clipped column: a region (uiBeginRegion). Custom drawing: reserve a rect (uiReserveLayoutRect) and register it for
//   input (uiRegisterClickableRect).
// - Root-level windows (uiBeginWindow): title bar with drag, maximize and close (embedded bitmaps), clipped body with a
//   resize grip.
// - Modal: begin the frame with uiBeginModalFrame and draw the background, its input reserved for the modal. Draw the
//   modal last with uiBeginModal/uiEndModal: it dims the backdrop and centers a fixed-size panel that fits the client
//   area, with a title and a clipped body. A modal has its own widget type and ID scope.
// - uiDisabledButton lays out and draws a button that takes no clicks.
// - uiCheckbox toggles a caller-owned b32. uiProgressBar draws a thin bar centered in a widget-high slot, so it lines
//   up with buttons and text of that height in a row. Dump values: 0/1 and the fraction.
// - uiBeginScroll takes explicit padding in 96-DPI units; 0 for content flush with the view.
// - The debug overlay organizes its views with tabs and a top/bottom splitter. Its Textures tab lists every live
//   texture (uiBeginList of tree rows) and draws the selected one over a checkerboard. Its Stats tab has a checkbox that
//   switches between the improved and the old distance field shader at once, for the app and the overlay.
//
// INTERACTION
// "Hot": the widget under the mouse that can take a click. "Active": the one being held. A press on a hot widget makes
// it active; a release while active and still over it is a click. An active widget gets the mouse even outside it, so
// a slider or scrollbar drag keeps going.
//
// SCROLLVIEWS
// The caller owns UiScroll. Content height is known only after the content ran, so the scrollbar uses last frame's.
// The wheel goes to the innermost scrollview the mouse was over last frame, so a nested view takes it from its parent.
// Content is clipped to the view (a scissor rect in the DrawList command). A long list (thousands of files) would
// overflow UI_MAX_WIDGETS, so uiBeginList says which rows of one height are in view; the app makes only those, and
// uiBeginList/uiEndList move the layout past the rest. Rows out of view are not widgets and not in the dump.
// A row the user clicks is an item: uiBeginItem takes a full-width row, highlights it under the mouse and returns the
// click; the widgets until uiEndItem lay out left to right over it, their ids under the item's. The caller keeps the
// selection and passes it in: a selected item is drawn highlighted and dumps value 1.
// Every widget in a list row must be the row's height: uiBeginList assumes one height. The app's Transfers window uses
// widget-high rows (text, bar, Cancel on Pending, read-only on Done and Failed). History warnings get their own
// row above the transfers bar so queue errors stay visible.
//
// DROPDOWN POPUP
// Only one dropdown list can be open. uiDropdown copies its items; uiEnd draws the list last, on top of everything and
// outside any clip. While open it takes every click: a pick selects, a click outside closes it.
//
// DRAWING
// Widgets push quads into the caller's DrawList with a clip rect and a texture (slot 0 is plain white, icons are
// sprites from the UI atlas (UiAtlas.h), glyphs come from the text atlas).
// uiDrawBox draws a widget's box from a UiBoxStyle: fill, border, corner radius. Any radius comes from one circle sprite
// cut into nine slices; without the sprite the corners are square. Text fields, dropdowns, their lists and checkboxes
// have a border; buttons, sliders, progress bars, scrollbar thumbs and a dropdown list's highlight are only rounded; list
// rows, tabs, splitters, windows and modals are square.
//
// TEXT
// Text.h does fonts, layout and the glyph atlas; the UI passes it the DrawList and the clip. Widgets draw their label
// on one line, cut at the widget's edge. uiText draws a text block: it wraps, aligns and takes markup as its TextStyle
// says; with height 0 it measures the text first to size itself. uiBegin and uiEnd begin and end the text frame: when
// a glyph didn't fit the atlas, uiEnd returns 1: the next frame grows the atlas and draws the glyphs this one skipped.
//
// TEXT FIELDS
// The caller's buffer (UiTextBuffer) is UTF-32, so every position is a character index; the field edits it in place,
// no copies or allocation. One field at a time has keyboard focus: a click gives it; a click elsewhere, Escape, or a
// frame the field isn't drawn in takes it. Typed and pasted text loses control characters ('\n' stays in a multiline
// field) and what doesn't fit the capacity. Keys: arrows (Up and Down in multiline), Home/End of the line,
// Backspace/Delete, Shift to select, a mouse drag to select, Ctrl+A/C/X/V. A shortcut is Ctrl without Alt, since AltGr
// arrives as Ctrl+Alt and its letters must type. No wrap, no undo, no word jumps. The caret is solid: blinking would
// need updates while idle. The caret's x is the txtMeasureWidth of the line's characters before it; a click
// binary-searches the line for the nearest caret position. A password field draws, and dumps, one star per character.
//
// CLIPBOARD
// The UI has its own clipboard, so a test never touches the OS one. The app syncs it: before uiBegin, when
// uiWantsPaste, it copies the OS clipboard in with uiSetClipboard; after uiEnd, uiGetCopiedText gives what a field
// copied, for the OS. The app converts between the OS clipboard's UTF-8 and the UI's UTF-32. A script run skips both.
//
// APP FILE LIST
// Its scrollview takes uiGetRemainingLayoutHeight minus one row, for the status line below it. Row ids include the row
// index, so a sort can change a file's widget id; FileList.txt uses those ids to check row order. Each cell of a row
// has its own ID scope because a file can be named after its size or type.

#include "Base.h"
#include "Maths.h"
#include "Memory.h"
#include "Platform.h"
#include "Renderer.h"
#include "Text.h"
#include "UiAtlas.h"

#define UI_SPACING 6.0f // NOTE: 96-DPI units between widgets in a row or column.

// NOTE: A zeroed icon is "no icon".
typedef struct UiIcon
{
    UiSprite sprite;
    f32 size; // NOTE: 96-DPI units, both sides.
    u32 color; // NOTE: DrawColor.
} UiIcon;

// NOTE: A zeroed icon draws none; an icon with a size but no loaded sprite draws the placeholder square.
typedef struct UiItem
{
    Str32 label;
    UiIcon icon;
} UiItem;

// NOTE: Owned by the caller, one per scrollview, zeroed to start at the top.
typedef struct UiScroll
{
    f32 offset; // NOTE: Pixels scrolled down from the top.
    f32 contentHeight; // NOTE: Pixels, measured last frame.
} UiScroll;

// NOTE: A text field's text, owned by the caller: data holds capacity characters, the first length of them are the UTF-32
// text.
typedef struct UiTextBuffer
{
    u32* data;
    uptr length;
    uptr capacity;
} UiTextBuffer;

typedef enum UiTextFlag
{
    UiTextFlag_Multiline = 1 << 0, // NOTE: Enter starts a new line, Up and Down move between lines, pasted newlines stay.
    UiTextFlag_Password = 1 << 1, // NOTE: Drawn and dumped as one star per character, never copied. Single line only.
} UiTextFlag;

typedef struct UiContext UiContext;

// NOTE: The UI state, zeroed, on the stack. 0 when the stack is full. Labels are drawn with font from text; 0 for
// either draws no labels.
UiContext* uiCreate(MemoryStack* stack, TextContext* text, TextFont* font);

void uiBegin(UiContext* ui, SysInput* input, DrawList* list);
// NOTE: Begin a frame with input reserved for the modal. Draw the background, then pair uiBeginModal with uiEndModal.
void uiBeginModalFrame(UiContext* ui, SysInput* input, DrawList* list);
// NOTE: Returns ui->hasChanged: run one more update so what the widgets changed gets drawn.
b32 uiEnd(UiContext* ui);

// NOTE: For widgets made in a loop: the index makes their labels unique.
void uiPushIndex(UiContext* ui, u32 index);
void uiPopId(UiContext* ui);
void uiBeginRow(UiContext* ui);
void uiEndRow(UiContext* ui);

b32 uiButton(UiContext* ui, Str32 label, f32 width);
void uiDisabledButton(UiContext* ui, Str32 label, f32 width);
b32 uiIconButton(UiContext* ui, Str32 label, UiIcon icon, f32 width);
void uiIcon(UiContext* ui, Str32 label, UiIcon icon);
// NOTE: Returns 1 when the value changed. Clicking the track jumps there, then drags.
b32 uiSlider(UiContext* ui, Str32 label, f32* value, f32 min, f32 max, f32 width);
// NOTE: A box and its label; a click toggles isChecked and returns 1.
b32 uiCheckbox(UiContext* ui, Str32 label, b32* isChecked, f32 width);
// NOTE: A thin bar filled to fraction (0 to 1), centered in a slot one widget high.
void uiProgressBar(UiContext* ui, Str32 label, f32 fraction, f32 width);
// NOTE: Returns 1 when the user picked a different item.
b32 uiDropdown(UiContext* ui, Str32 label, const UiItem* items, u32 itemCount, u32* selected, f32 width);
// NOTE: The text is also the label. Width 0 fills the row or column; height 0 fits the text. The UI sets style.scale.
void uiText(UiContext* ui, Str32 text, const TextStyle* style, f32 width, f32 height);
void uiBeginScroll(UiContext* ui, Str32 label, UiScroll* scroll, f32 width, f32 height, f32 padding);
void uiEndScroll(UiContext* ui);

// NOTE: Rows [first, end) of a list are in view; uiBeginList and uiEndList take the space of the others.
typedef struct UiList
{
    u32 first;
    u32 end;
    u32 rowCount;
    f32 top; // NOTE: Window pixels.
    f32 rowStep; // NOTE: Pixels from one row's top to the next one's.
} UiList;

// NOTE: A long list in a scrollview, rowHeight (96-DPI units) the height of every row: make only rows [first, end),
// one widget or uiBeginRow/uiEndRow each, then call uiEndList. Call in the scrollview's column, not in a row.
UiList uiBeginList(UiContext* ui, u32 rowCount, f32 rowHeight);
void uiEndList(UiContext* ui, UiList list);
// NOTE: A clickable list row, height in 96-DPI units, full width: it highlights under the mouse and returns 1 when
// clicked. The widgets between uiBeginItem and uiEndItem lay out left to right inside it, drawn over its highlight.
// NOTE: The item takes the press first, so only non-interactive widgets (text, icons) go inside. A selected item is
// drawn highlighted.
b32 uiBeginItem(UiContext* ui, Str32 label, f32 height, b32 isSelected);
void uiEndItem(UiContext* ui);
// NOTE: Returns 1 when the text changed. Height 0 is one widget high. The label is the id, not drawn.
b32 uiTextField(UiContext* ui, Str32 label, UiTextBuffer* text, u32 flags, f32 width, f32 height);

// NOTE: 1 when this update's input pastes into the focused field: put the OS clipboard in with uiSetClipboard before
// uiBegin.
b32 uiWantsPaste(UiContext* ui, SysInput* input);
// NOTE: Copies text into the UI's clipboard, cut to UI_MAX_CLIPBOARD characters.
void uiSetClipboard(UiContext* ui, Str32 text);
// NOTE: The UI's clipboard when a field copied into it this update, else size 0: put it on the OS clipboard.
Str32 uiGetCopiedText(UiContext* ui);

typedef struct UiRect
{
    f32 x;
    f32 y;
    f32 w;
    f32 h;
} UiRect;

typedef struct UiWindow
{
    f32 x;
    f32 y;
    f32 width;
    f32 height;
    b32 isMaximized;
} UiWindow;

// NOTE: How a box looks. A border needs an opaque fill: the fill is drawn over a box of the border's color.
typedef struct UiBoxStyle
{
    u32 fill;
    u32 border; // NOTE: One physical pixel wide, inside the box. 0 draws none.
    f32 radius; // NOTE: 96-DPI units, at most half the box's shorter side.
} UiBoxStyle;

// NOTE: Draws a box, rect in window pixels, moved to whole ones so its edges are sharp. No layout, no input.
void uiDrawBox(UiContext* ui, UiRect rect, const UiBoxStyle* style);

// NOTE: At the root, open a clipped window body. The caller owns restore bounds in 96-DPI units and calls this
// while isShown is true. Close clears isShown. Pair with uiEndWindow even if Close was clicked this frame.
void uiBeginWindow(UiContext* ui, Str32 title, UiWindow* window, b32* isShown);
// NOTE: Ends the window body layout and clip and finishes drawing the window.
void uiEndWindow(UiContext* ui);

// NOTE: Draw a dim backdrop and a centered panel sized in 96-DPI units, limited to the client area.
void uiBeginModal(UiContext* ui, Str32 title, f32 width, f32 height);
void uiEndModal(UiContext* ui);

// NOTE: Draw a full-width strip of equal-width tabs. Pass a nonempty label array and a caller-owned selected index.
void uiTabs(UiContext* ui, const Str32* labels, u32 count, u32* selected);

// NOTE: Advance the layout and return the reserved rectangle in window pixels for custom drawing. Width and height
// are in 96-DPI units, clamped to available space. Use zero to fill the remaining space on that axis.
UiRect uiReserveLayoutRect(UiContext* ui, f32 width, f32 height);
// NOTE: Read available row or column width in 96-DPI units without advancing the layout.
f32 uiGetRemainingLayoutWidth(UiContext* ui);
// NOTE: Read the height left in a column with a height (the window's) in 96-DPI units, without advancing the layout.
f32 uiGetRemainingLayoutHeight(UiContext* ui);
// NOTE: Reserve a rectangle, clip to it, and start a column inset by padding on all sides in 96-DPI units.
void uiBeginRegion(UiContext* ui, f32 width, f32 height, f32 padding);
// NOTE: End the current region and resume the parent layout after the reserved rectangle.
void uiEndRegion(UiContext* ui);

// NOTE: Fill the remaining space with a top and bottom pane separated by a draggable bar. Pass the caller-owned
// fraction of available pane height for the top pane. Draw the top pane first. Splitters cannot be nested.
void uiBeginSplit(UiContext* ui, Str32 label, f32* topPaneFraction);
// NOTE: End the top pane and enter the bottom pane. Finish the bottom pane with uiEndRegion.
void uiBeginSplitBottomPane(UiContext* ui);

// NOTE: Draw one row with a left-aligned label and a right-aligned value. Use a unique label for the widget ID.
void uiLabelValue(UiContext* ui, Str32 label, Str32 value);
#define UI_TREE_ROW_HEIGHT 18.0f
// NOTE: Draw one indented row and return its selection click. The first line of description is fitted to the row.
// Pass a caller-owned expanded state to show a separate toggle, or zero for a leaf.
b32 uiTreeRow(UiContext* ui, Str32 label, Str32 description, u32 depth, b32 isSelected, b32* isExpanded);
// NOTE: Register a custom-drawn rectangle in window pixels for input and widget dumps. Return its click and write
// whether it is hot so the caller can draw feedback. This does not reserve layout space or draw anything.
b32 uiRegisterClickableRect(UiContext* ui, Str32 label, UiRect rect, b32* isHot);
