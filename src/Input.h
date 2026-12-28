#pragma once

// Fills SysInput from OS events. Used by the platform layer, not by app code. Plain logic,
// kept apart from Win32Platform.c so the unit tests reach it.

#include "Platform.h"

void inpSetButton(ButtonState* button, b32 isDown);
// Releases everything held: the window lost focus, so the key and button ups will go elsewhere.
void inpReleaseAll(SysInput* input);
// Takes one UTF-16 unit from WM_CHAR; a pair arrives as two calls. pendingHigh holds the first
// half of a pair between the calls; zero it to drop a half pair.
void inpAddChar16(SysInput* input, u16* pendingHigh, u32 unit);
// Clears the per-update edges, wheel and text after an update consumed them.
void inpEndUpdate(SysInput* input);
