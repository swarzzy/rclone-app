#pragma once

// Text and drawing helpers the app's screens share (App.c, TransferUi.c). Results are pushed on stack.

#include "Memory.h"
#include "Text.h"
#include "Ui.h"

#define APP_SIZE_WIDTH 90.0f
#define APP_TEXT_SIZE 14.0f
#define APP_TEXT_COLOR DrawColor(225, 227, 232, 255)
#define APP_ERROR_COLOR DrawColor(224, 163, 90, 255)
#define APP_BUTTON_HEIGHT 28.0f // NOTE: The UI's widget height.

void appDrawRowText(UiContext* ui, TextFont* font, Str8 text, TextAlign align, f32 width, f32 height, u32 color);
// A status or an error, wrapped to the window's width.
void appDrawMessage(UiContext* ui, TextFont* font, Str8 text, u32 color);
// One cell of a row. Each cell has its own id scope, since a name can match another cell's text.
void appDrawCell(UiContext* ui, TextFont* font, u32 column, Str8 text, TextAlign align, f32 width, f32 height);

// Binary units, as Windows Explorer shows them: 1 KB is 1024 bytes.
Str8 appFormatSize(MemoryStack* stack, uptr size);
// The last part of a path, pointing into it: "b" of "a/b".
Str8 appGetLastPathPart(Str8 path);
