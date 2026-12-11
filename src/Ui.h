#pragma once

// Immediate-mode UI. A widget is a function call that lays itself out, draws, and returns what happened:
//
//     uiBegin(ui, input, &list);
//     if (uiButton(ui, Str8Lit("Sync"), 0)) { ... }
//     uiSlider(ui, Str8Lit("Bandwidth"), &limit, 0.0f, 100.0f, 200);
//     uiEnd(ui);
//
// IDs hash the label with the ID stack (uiPushIndex, and every scrollview or dropdown pushes its own), so a label
// must be unique within its scope. There is no text rendering yet: labels name widgets for IDs and the test dump,
// and widgets draw a placeholder bar where the text will go.
//
// Sizes passed in are 96-DPI units, scaled by the input's dpiScale. A width of 0 fills the space left in the row
// or column; a scrollview height of 0 fills the window's height that is left. Rects stored and dumped are window pixels.

#include "Base.h"
#include "Maths.h"
#include "Memory.h"
#include "Platform.h"
#include "Renderer.h"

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

typedef struct UiContext UiContext;

// NOTE: The UI state, zeroed, on the stack. 0 when the stack is full.
UiContext* uiCreate(MemoryStack* stack);

void uiBegin(UiContext* ui, SysInput* input, DrawList* list);
// NOTE: Returns ui->changed: run one more update so what the widgets changed gets drawn.
b32 uiEnd(UiContext* ui);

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
