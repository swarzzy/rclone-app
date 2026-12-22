#pragma once

// Text: TrueType fonts (stb_truetype), a glyph cache baked on demand into one SDF atlas texture, and a layout that
// wraps, aligns and draws UTF-32 text into a DrawList.
//
// FONTS
// txtAddFont takes a font file's bytes (.ttf, .otf, or the first font of a .ttc), which must outlive the context, and
// returns the font; style.font picks it for a draw. Any codepoint up to U+10FFFF works, but only the font's own glyphs
// draw: a codepoint the font lacks draws its missing-glyph box. No shaping: one codepoint is one glyph, left to right,
// so Arabic letters don't join and Hebrew isn't reversed.
//
// KERNING
// txtAddFont looks up every glyph pair of the font once and keeps the result as a small table, so its time and temporary
// memory grow with the glyph count squared. A font with more than 4096 glyphs draws without kerning.
//
// GLYPH CACHE
// A glyph is baked the first time it is drawn, as a signed distance field at TEXT_BAKE_SIZE, into one
// R8 texture; any size draws from that one bake (the pixel shader turns distance into coverage). Glyphs are cached per
// font and codepoint, until the app exits. txtPrewarm bakes a range of codepoints ahead of time, so their first draw
// doesn't pay for the bake.
//
// The atlas starts at TEXT_ATLAS_SIZE squared. When a glyph doesn't fit, it and every later new glyph are skipped for that
// frame and txtEndFrame returns 1, so the caller draws once more; the next txtBeginFrame doubles the atlas's width or
// height, keeping the baked glyphs. The cache closes when the atlas is full at TEXT_MAX_ATLAS_SIZE squared, the cache
// table is full or a bigger texture can't be created: baked glyphs keep drawing, new ones are skipped for good.
//
// LAYOUT
// Lines break at '\n' and, when the style wraps, before a word that would cross the box's right edge (a word wider
// than the box breaks between characters, so CJK text without spaces wraps too). Spaces at a wrap are dropped.
// Justify stretches the spaces of every line that a wrap ended to the box width; the last line of a paragraph is
// left-aligned. Each line is as tall as the font's line height at its largest text, times the style's lineHeight, the
// extra split evenly above and below.
//
// MARKUP
// With style.markup set, tags change the style until their closing tag; they nest. Anything else, including a tag
// that can't apply (bad value, nothing to close, nested too deep), is drawn as text.
//
//     <size=20>big</size>          size in 96-DPI units, 1..400
//     <color=#ff8040>orange</color> also #rrggbbaa

#include "Base.h"
#include "Maths.h"
#include "Memory.h"
#include "Renderer.h"

#define TEXT_ATLAS_SIZE 2048
#define TEXT_MAX_ATLAS_SIZE 8192 // NOTE: The longest texture side every Direct3D 10 GPU takes.
#define TEXT_BAKE_SIZE 32.0f // NOTE: Em size in pixels that glyphs are baked at.

typedef enum TextAlign
{
    TextAlign_Left,
    TextAlign_Center,
    TextAlign_Right,
    TextAlign_Justify,
    TextAlign_Count
} TextAlign;

typedef enum TextVAlign
{
    TextVAlign_Top,
    TextVAlign_Center,
    TextVAlign_Bottom,
    TextVAlign_Count
} TextVAlign;

typedef struct TextFont TextFont;

// NOTE: Sizes are 96-DPI units; scale multiplies them all (sizes in tags too). A zeroed style draws nothing.
typedef struct TextStyle
{
    TextFont* font;
    f32 size; // NOTE: Em size.
    u32 color; // NOTE: DrawColor.
    f32 lineHeight; // NOTE: Multiplies the font's line height. 0 counts as 1.
    f32 letterSpacing; // NOTE: Added after every character.
    TextAlign align;
    TextVAlign valign;
    b32 wrap;
    b32 markup;
    f32 scale;
} TextStyle;

typedef struct TextBox
{
    f32 x;
    f32 y;
    f32 w;
    f32 h;
    u32 maxLineCount; // NOTE: 0 uses the default layout limit.
    // NOTE: Drop characters past the width instead of wrapping. Draw only when the resulting lines fit the height.
    b32 shouldTruncateToFit;
} TextBox;

typedef struct TextContext TextContext;

// NOTE: Creates the atlas texture, so call it after rInit. 0 when the stack is full or the atlas can't be created.
TextContext* txtCreate(MemoryStack* stack);
// NOTE: Returns 0 when the bytes aren't a font stb_truetype reads, or 8 fonts are added already. The kerning table goes on
// permanent, which must outlive the context. temporary is rewound before returning; it needs 2 bytes per glyph pair.
TextFont* txtAddFont(TextContext* text, Str8 file, MemoryStack* permanent, MemoryStack* temporary);

// NOTE: Bakes the font's glyphs for codepoints first..last into the cache, as if they were drawn.
void txtPrewarm(TextContext* text, TextFont* font, u32 first, u32 last);

// NOTE: Call once per frame around the text calls. May replace the atlas texture, so a DrawList from before it is stale.
void txtBeginFrame(TextContext* text);
// NOTE: Uploads glyphs baked this frame. Returns 1 when some glyphs didn't fit and the atlas can grow: draw another
// frame.
b32 txtEndFrame(TextContext* text);

typedef struct TextCacheInfo
{
    u32 glyphCount;
    u32 atlasWidth;
    u32 atlasHeight;
    b32 isClosed; // NOTE: New glyphs are skipped.
} TextCacheInfo;

TextCacheInfo txtGetCacheInfo(const TextContext* text);

// NOTE: The box sets text position, alignment and line layout in pixels. The clip is the renderer's scissor: it
// hides pixels outside its edges (for example, in a scroll view) without changing layout or measurements.
// Returns the width of the longest line and the height of all laid-out lines. Pass list 0 to measure only.
Vector2 txtDraw(TextContext* text, DrawList* list, DrawRect clip, Str32 string, const TextStyle* style, TextBox box);
// NOTE: The width of string drawn as one line, trailing spaces included (txtDraw drops them), for carets. No markup;
// box, alignment and wrap don't matter.
f32 txtWidth(TextContext* text, Str32 string, const TextStyle* style);
