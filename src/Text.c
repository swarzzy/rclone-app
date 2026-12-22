#define MM_SCOPE_NAME "Text"

#include "Text.h"
#include "Platform.h"
#include "Strings.h"

#include <string.h>

#define TEXT_MAX_FONTS 8
// NOTE: The glyph cache is a hash table of 2^16 = 65536 slots, open addressing. A key's slot is the top 16 bits of
// its hash, which is why the size is given in bits.
#define TEXT_CACHE_BITS 16
#define TEXT_CACHE_SIZE (1u << TEXT_CACHE_BITS)
#define TEXT_CACHE_LIMIT (TEXT_CACHE_SIZE / 4 * 3) // NOTE: Open addressing slows down near full, so stop at 3/4.
#define TEXT_MAX_CHARS 4096 // NOTE: Characters per txtDraw; the rest is cut off.
#define TEXT_MAX_LINES 1024
#define TEXT_MAX_TAG_DEPTH 16
#define TEXT_MAX_KERN_GLYPHS 4096 // NOTE: Glyphs in a font with kerning: its temporary grid takes 32 MB.
#define TEXT_SDF_PADDING 4 // NOTE: Pixels of distance field around each glyph, at TEXT_BAKE_SIZE.
#define TEXT_SDF_ON_EDGE 128 // NOTE: The SDF value at the outline; the shader expects 128 / 255.
#define TEXT_SCRATCH_SIZE Megabytes(1) // NOTE: stb_truetype's allocations while baking one glyph.
#define TEXT_MIN_TAG_SIZE 1
#define TEXT_MAX_TAG_SIZE 400

// NOTE: stb_truetype allocates from the context's scratch stack (fontinfo.userdata), which is rewound after each glyph.
#define STBTT_malloc(size, user) mmStackPush((MemoryStack*)(user), (size))
#define STBTT_free(p, user) ((void)(p), (void)(user))
#define STBTT_assert(c) Assert(c)
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#endif
#include <stb/stb_truetype.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

struct TextFont
{
    stbtt_fontinfo info;
    u32 index; // NOTE: In text->fonts, part of the glyph cache key.
    f32 bakeScale; // NOTE: Font units to pixels at TEXT_BAKE_SIZE.
    // NOTE: Metrics in ems.
    f32 ascent;
    f32 descent; // NOTE: Positive, below the baseline.
    f32 lineHeight; // NOTE: Ascent, descent and line gap.

    // NOTE: Kerning. Glyphs that kern alike as the left glyph of a pair share a left class, and as the right one a right
    // class. All 0 in a font without kerning.
    u16* kernLeftClasses; // NOTE: By glyph index.
    u16* kernRightClasses; // NOTE: By glyph index.
    i16* kernValues; // NOTE: Font units, a row per left class, a column per right class.
    u32 kernRightClassCount;
};

// NOTE: A baked glyph. Sizes are pixels at TEXT_BAKE_SIZE, y down; x0, y0 is the SDF's top-left from the pen on the
// baseline. w and h are 0 for a glyph with no outline (space).
typedef struct TextGlyph
{
    u32 key; // NOTE: txtGlyphKey; 0 is an empty slot.
    i32 index; // NOTE: Glyph index in its font, for kerning.
    f32 advance;
    i32 x0;
    i32 y0;
    i32 w;
    i32 h;
    i32 atlasX;
    i32 atlasY;
} TextGlyph;

// NOTE: One character of the string being laid out, in pixels.
typedef struct TextChar
{
    u32 codepoint;
    const TextGlyph* glyph; // NOTE: 0 for '\n'.
    f32 size;
    u32 color;
    f32 advance; // NOTE: With kerning to the next character and letter spacing.
} TextChar;

typedef struct TextLine
{
    u32 first; // NOTE: Characters first..end-1, without the spaces and '\n' that end the line.
    u32 end;
    f32 width;
    f32 size; // NOTE: The largest text on the line, which sets its height.
    u32 spaces;
    b32 stretch; // NOTE: Justified: the spaces grow to fill the box.
} TextLine;

typedef enum TextTagType
{
    TextTagType_None,
    TextTagType_Size,
    TextTagType_Color,
    TextTagType_EndSize,
    TextTagType_EndColor,
    TextTagType_Count
} TextTagType;

typedef struct TextTag
{
    TextTagType type;
    f32 size;
    u32 color;
} TextTag;

struct TextContext
{
    TextFont fonts[TEXT_MAX_FONTS];
    u32 fontCount;

    // NOTE: The atlas, R8, its pixels kept by the renderer. Glyphs are packed in shelves: rows as tall as their tallest
    // glyph, from shelfLeft to the atlas's right edge. After a growth step they fill only the half it added.
    u32 texture;
    i32 atlasWidth;
    i32 atlasHeight;
    i32 maxAtlasSize; // NOTE: TEXT_MAX_ATLAS_SIZE; the tests set a smaller one.
    i32 shelfLeft;
    i32 shelfX;
    i32 shelfY;
    i32 shelfHeight;
    // NOTE: Atlas rows changed since the last upload, first to end - 1. Both 0 when none did.
    i32 dirtyFirstRow;
    i32 dirtyEndRow;
    b32 shouldGrow; // NOTE: A glyph didn't fit this frame; the atlas grows on the next txtBeginFrame.
    b32 isClosed; // NOTE: No new glyphs until the app restarts.
    TextGlyph cache[TEXT_CACHE_SIZE];
    u32 cacheCount;
    MemoryStack scratch;

    TextChar chars[TEXT_MAX_CHARS];
    TextLine lines[TEXT_MAX_LINES];
};

TextContext* txtCreate(MemoryStack* stack)
{
    MemoryStackMark mark = mmStackGetMarkNamed(stack, "text context");
    TextContext* text = mmStackPush(stack, sizeof(TextContext));
    mmStackGetMarkNamed(stack, "glyph scratch");
    void* scratch = mmStackPush(stack, TEXT_SCRATCH_SIZE);
    u32 texture = RENDER_WHITE_TEXTURE;
    if (text && scratch)
    {
        texture = rCreateTexture("font atlas", 0, TEXT_ATLAS_SIZE, TEXT_ATLAS_SIZE, RenderFormat_R8);
    }
    if (texture == RENDER_WHITE_TEXTURE)
    {
        mmStackRewind(stack, mark);
        return 0;
    }
    memset(text, 0, sizeof(TextContext));
    text->texture = texture;
    text->atlasWidth = TEXT_ATLAS_SIZE;
    text->atlasHeight = TEXT_ATLAS_SIZE;
    text->maxAtlasSize = TEXT_MAX_ATLAS_SIZE;
    text->scratch = mmStackCreate(scratch, TEXT_SCRATCH_SIZE);
    return text;
}

// NOTE: Gives identical grid rows one class and moves each class's row to the top, in class order. Returns the class
// count.
static u32 txtMergeKernRows(i16* grid, u32 glyphCount, u16* leftClasses)
{
    uptr rowSize = glyphCount * sizeof(i16);
    u32 classCount = 0;
    for (u32 glyph = 0; glyph < glyphCount; glyph += 1)
    {
        const i16* glyphRow = grid + glyph * glyphCount;
        u32 class = 0;
        while (class < classCount && memcmp(grid + class * glyphCount, glyphRow, rowSize) != 0)
        {
            class += 1;
        }

        if (class == classCount)
        {
            // NOTE: classCount <= glyph, so this overwrites only rows already merged, or the row with itself.
            memmove(grid + class * glyphCount, glyphRow, rowSize);
            classCount += 1;
        }
        leftClasses[glyph] = (u16)class;
    }
    return classCount;
}

static b32 txtAreKernColumnsEqual(const i16* grid, u32 glyphCount, u32 rowCount, u32 firstColumn, u32 secondColumn)
{
    for (u32 row = 0; row < rowCount; row += 1)
    {
        const i16* values = grid + row * glyphCount;
        if (values[firstColumn] != values[secondColumn])
        {
            return 0;
        }
    }
    return 1;
}

// NOTE: The same for the columns of the grid's first rowCount rows; each class's column moves to the left.
static u32 txtMergeKernColumns(i16* grid, u32 glyphCount, u32 rowCount, u16* rightClasses)
{
    u32 classCount = 0;
    for (u32 glyph = 0; glyph < glyphCount; glyph += 1)
    {
        u32 class = 0;
        while (class < classCount && !txtAreKernColumnsEqual(grid, glyphCount, rowCount, class, glyph))
        {
            class += 1;
        }

        if (class == classCount)
        {
            for (u32 row = 0; row < rowCount; row += 1)
            {
                i16* values = grid + row * glyphCount;
                values[class] = values[glyph];
            }
            classCount += 1;
        }
        rightClasses[glyph] = (u16)class;
    }
    return classCount;
}

// NOTE: Asks stb_truetype for every glyph pair once, so layout doesn't search the font's bytes. The font stays without
// kerning when it has too many glyphs or a stack is full.
static void txtBuildKerning(TextFont* font, MemoryStack* permanent, MemoryStack* temporary)
{
    u32 glyphCount = (u32)font->info.numGlyphs;
    // TODO: Grid rows and columns only for the glyphs the kerning data lists. That lifts the limit for fonts with Chinese
    // and Latin glyphs.
    if (glyphCount > TEXT_MAX_KERN_GLYPHS)
    {
        LogError("a font draws without kerning: it has %u glyphs, the limit is %u", glyphCount, TEXT_MAX_KERN_GLYPHS);
        return;
    }

    MemoryStackMark permanentMark = mmStackGetMarkNamed(permanent, "kerning");
    MemoryStackMark temporaryMark = mmStackGetMarkNamed(temporary, "kerning grid");
    u16* leftClasses = mmStackPush(permanent, glyphCount * sizeof(u16));
    u16* rightClasses = mmStackPush(permanent, glyphCount * sizeof(u16));
    i16* grid = mmStackPush(temporary, (uptr)glyphCount * glyphCount * sizeof(i16));
    i16* values = 0;
    u32 leftClassCount = 0;
    u32 rightClassCount = 0;
    if (leftClasses && rightClasses && grid)
    {
        for (u32 left = 0; left < glyphCount; left += 1)
        {
            for (u32 right = 0; right < glyphCount; right += 1)
            {
                grid[left * glyphCount + right] = (i16)stbtt_GetGlyphKernAdvance(&font->info, (int)left, (int)right);
            }
        }
        leftClassCount = txtMergeKernRows(grid, glyphCount, leftClasses);
        rightClassCount = txtMergeKernColumns(grid, glyphCount, leftClassCount, rightClasses);
        values = mmStackPush(permanent, (uptr)leftClassCount * rightClassCount * sizeof(i16));
    }

    if (values)
    {
        for (u32 leftClass = 0; leftClass < leftClassCount; leftClass += 1)
        {
            memcpy(values + leftClass * rightClassCount, grid + leftClass * glyphCount, rightClassCount * sizeof(i16));
        }
        font->kernLeftClasses = leftClasses;
        font->kernRightClasses = rightClasses;
        font->kernValues = values;
        font->kernRightClassCount = rightClassCount;
    }
    else
    {
        LogError("a font draws without kerning: no memory for its table");
        mmStackRewind(permanent, permanentMark);
    }
    mmStackRewind(temporary, temporaryMark);
}

// NOTE: Font units to add between two neighbouring glyphs.
static i32 txtGetKernUnits(const TextFont* font, i32 leftGlyph, i32 rightGlyph)
{
    if (!font->kernValues)
    {
        return 0;
    }
    u32 leftClass = font->kernLeftClasses[leftGlyph];
    u32 rightClass = font->kernRightClasses[rightGlyph];
    return font->kernValues[leftClass * font->kernRightClassCount + rightClass];
}

// NOTE: stb_truetype doesn't check offsets against the file size, so this is for trusted fonts (ones we ship).
TextFont* txtAddFont(TextContext* text, Str8 file, MemoryStack* permanent, MemoryStack* temporary)
{
    if (text->fontCount == TEXT_MAX_FONTS || file.size < 12)
    {
        return 0;
    }
    TextFont* font = &text->fonts[text->fontCount];
    int offset = stbtt_GetFontOffsetForIndex(file.data, 0);
    if (offset < 0 || !stbtt_InitFont(&font->info, file.data, offset))
    {
        return 0;
    }
    font->info.userdata = &text->scratch;
    font->index = text->fontCount;
    font->bakeScale = stbtt_ScaleForMappingEmToPixels(&font->info, TEXT_BAKE_SIZE);
    int ascent = 0;
    int descent = 0;
    int lineGap = 0;
    stbtt_GetFontVMetrics(&font->info, &ascent, &descent, &lineGap);
    f32 em = stbtt_ScaleForMappingEmToPixels(&font->info, 1.0f);
    font->ascent = (f32)ascent * em;
    font->descent = -(f32)descent * em;
    font->lineHeight = (f32)(ascent - descent + lineGap) * em;
    if (font->info.gpos || font->info.kern)
    {
        txtBuildKerning(font, permanent, temporary);
    }
    text->fontCount += 1;
    return font;
}

static void txtMarkRowsDirty(TextContext* text, i32 firstRow, i32 endRow)
{
    if (text->dirtyEndRow == 0)
    {
        text->dirtyFirstRow = firstRow;
        text->dirtyEndRow = endRow;
        return;
    }
    text->dirtyFirstRow = iMin(text->dirtyFirstRow, firstRow);
    text->dirtyEndRow = iMax(text->dirtyEndRow, endRow);
}

static void txtCloseCache(TextContext* text, const char* reason)
{
    text->isClosed = 1;
    LogError("glyph cache closed at %u glyphs, new ones won't draw: %s", text->cacheCount, reason);
}

// NOTE: Doubles the atlas's width when it is square, else its height. Glyph positions are in pixels, so cached glyphs
// stay valid.
static void txtGrowAtlas(TextContext* text)
{
    i32 oldWidth = text->atlasWidth;
    i32 oldHeight = text->atlasHeight;
    b32 isWidthDoubled = oldWidth == oldHeight;
    i32 newWidth = oldWidth;
    i32 newHeight = oldHeight;
    if (isWidthDoubled)
    {
        newWidth *= 2;
    }
    else
    {
        newHeight *= 2;
    }

    u32 newTexture = rCreateTexture("font atlas", 0, (u32)newWidth, (u32)newHeight, RenderFormat_R8);
    if (newTexture == RENDER_WHITE_TEXTURE)
    {
        txtCloseCache(text, "can't create a bigger atlas");
        return;
    }
    for (u32 y = 0; y < (u32)oldHeight; y += 1)
    {
        memcpy(rGetTextureRow(newTexture, y), rGetTextureRow(text->texture, y), (uptr)oldWidth);
    }
    rDestroyTexture(text->texture);

    text->texture = newTexture;
    text->atlasWidth = newWidth;
    text->atlasHeight = newHeight;
    text->shelfLeft = isWidthDoubled ? oldWidth : 0;
    text->shelfX = text->shelfLeft;
    text->shelfY = isWidthDoubled ? 0 : oldHeight;
    text->shelfHeight = 0;
    txtMarkRowsDirty(text, 0, oldHeight);
}

void txtBeginFrame(TextContext* text)
{
    if (text->shouldGrow)
    {
        text->shouldGrow = 0;
        txtGrowAtlas(text);
    }
}

b32 txtEndFrame(TextContext* text)
{
    if (text->dirtyEndRow > 0)
    {
        u32 rowCount = (u32)(text->dirtyEndRow - text->dirtyFirstRow);
        rUpdateTexture(text->texture, (u32)text->dirtyFirstRow, rowCount);
        text->dirtyFirstRow = 0;
        text->dirtyEndRow = 0;
    }
    return text->shouldGrow;
}

TextCacheInfo txtGetCacheInfo(const TextContext* text)
{
    TextCacheInfo info =
    {
        .glyphCount = text->cacheCount,
        .atlasWidth = (u32)text->atlasWidth,
        .atlasHeight = (u32)text->atlasHeight,
        .isClosed = text->isClosed,
    };
    return info;
}

static b32 txtParseSize(Str32 digits, f32* size)
{
    if (digits.size == 0 || digits.size > 3)
    {
        return 0;
    }
    u32 value = 0;
    for (uptr i = 0; i < digits.size; i += 1)
    {
        if (digits.data[i] < '0' || digits.data[i] > '9')
        {
            return 0;
        }
        value = value * 10 + (digits.data[i] - '0');
    }
    if (value < TEXT_MIN_TAG_SIZE || value > TEXT_MAX_TAG_SIZE)
    {
        return 0;
    }
    *size = (f32)value;
    return 1;
}

// NOTE: #rrggbb or #rrggbbaa, without the #.
static b32 txtParseColor(Str32 hex, u32* color)
{
    if (hex.size != 6 && hex.size != 8)
    {
        return 0;
    }
    u8 channels[4] = {0, 0, 0, 255};
    for (uptr i = 0; i < hex.size; i += 2)
    {
        i32 high = str32HexDigit(hex.data[i]);
        i32 low = str32HexDigit(hex.data[i + 1]);
        if (high < 0 || low < 0)
        {
            return 0;
        }
        channels[i / 2] = (u8)(high * 16 + low);
    }
    *color = DrawColor(channels[0], channels[1], channels[2], channels[3]);
    return 1;
}

// NOTE: Returns the length of the tag that starts at s[at] ('<'), or 0 when it isn't one.
static uptr txtParseTag(Str32 s, uptr at, TextTag* tag)
{
    uptr end = at + 1;
    while (end < s.size && s.data[end] != '>' && s.data[end] != '<')
    {
        end += 1;
    }
    if (s.data[at] != '<' || end == s.size || s.data[end] != '>')
    {
        return 0;
    }
    Str32 body =
    {
        .data = s.data + at + 1,
        .size = end - at - 1,
    };
    if (str32Equals(body, Str32Lit("/size")))
    {
        tag->type = TextTagType_EndSize;
    }
    else if (str32Equals(body, Str32Lit("/color")))
    {
        tag->type = TextTagType_EndColor;
    }
    else if (str32StartsWith(body, Str32Lit("size=")))
    {
        Str32 value =
        {
            .data = body.data + 5,
            .size = body.size - 5,
        };
        if (!txtParseSize(value, &tag->size))
        {
            return 0;
        }
        tag->type = TextTagType_Size;
    }
    else if (str32StartsWith(body, Str32Lit("color=#")))
    {
        Str32 value =
        {
            .data = body.data + 7,
            .size = body.size - 7,
        };
        if (!txtParseColor(value, &tag->color))
        {
            return 0;
        }
        tag->type = TextTagType_Color;
    }
    else
    {
        return 0;
    }
    return end - at + 1;
}

// NOTE: Bakes the glyph's SDF into the atlas. Returns 0 when the atlas is full.
static b32 txtBakeGlyph(TextContext* text, TextFont* font, u32 codepoint, TextGlyph* glyph)
{
    // NOTE: Index 0, the font's missing-glyph box, when the font has no glyph for the codepoint.
    int index = stbtt_FindGlyphIndex(&font->info, (int)codepoint);
    int advance = 0;
    int leftBearing = 0;
    stbtt_GetGlyphHMetrics(&font->info, index, &advance, &leftBearing);
    glyph->index = index;
    glyph->advance = (f32)advance * font->bakeScale;

    MemoryStackMark mark = mmStackGetMarkNamed(&text->scratch, "glyph scratch");
    int w = 0;
    int h = 0;
    int x0 = 0;
    int y0 = 0;
    f32 distanceScale = (f32)TEXT_SDF_ON_EDGE / (f32)TEXT_SDF_PADDING;
    u8* sdf = stbtt_GetGlyphSDF(&font->info, font->bakeScale, index, TEXT_SDF_PADDING, TEXT_SDF_ON_EDGE, distanceScale,
                                &w, &h, &x0, &y0);
    b32 fits = 1;
    if (sdf)
    {
        // NOTE: A pixel of gap right of and below every glyph, so bilinear filtering at a quad's edge doesn't pick up the
        // neighbour. Also at the atlas's edges: a growth step puts glyphs there.
        if (text->shelfX + w >= text->atlasWidth)
        {
            text->shelfY += text->shelfHeight + 1;
            text->shelfX = text->shelfLeft;
            text->shelfHeight = 0;
        }
        fits = text->shelfX + w < text->atlasWidth && text->shelfY + h < text->atlasHeight;
    }
    if (sdf && fits)
    {
        for (i32 y = 0; y < h; y += 1)
        {
            u8* row = rGetTextureRow(text->texture, (u32)(text->shelfY + y)) + text->shelfX;
            memcpy(row, sdf + y * w, (uptr)w);
        }
        glyph->x0 = x0;
        glyph->y0 = y0;
        glyph->w = w;
        glyph->h = h;
        glyph->atlasX = text->shelfX;
        glyph->atlasY = text->shelfY;
        text->shelfX += w + 1;
        text->shelfHeight = iMax(text->shelfHeight, h);
        txtMarkRowsDirty(text, text->shelfY, text->shelfY + h);
    }
    mmStackRewind(&text->scratch, mark);
    return fits;
}

// NOTE: Codepoints take 21 bits, the font index the bits above. Plus 1, so no key is 0.
static u32 txtGlyphKey(TextFont* font, u32 codepoint)
{
    return (codepoint | (font->index << 21)) + 1;
}

// NOTE: The cached glyph, baked now if it is new. 0 when it doesn't fit, or an earlier one didn't.
static const TextGlyph* txtGetGlyph(TextContext* text, TextFont* font, u32 codepoint)
{
    u32 key = txtGlyphKey(font, codepoint);
    // NOTE: Fibonacci hashing: the top bits of the product spread neighbouring keys apart.
    u32 slot = (key * 2654435761u) >> (32 - TEXT_CACHE_BITS);
    while (text->cache[slot].key != 0)
    {
        if (text->cache[slot].key == key)
        {
            return &text->cache[slot];
        }
        slot = (slot + 1) & (TEXT_CACHE_SIZE - 1);
    }
    // NOTE: Before the bake: it is the slow part.
    if (text->isClosed || text->shouldGrow)
    {
        return 0;
    }
    if (text->cacheCount >= TEXT_CACHE_LIMIT)
    {
        txtCloseCache(text, "its table is full");
        return 0;
    }
    TextGlyph glyph =
    {
        .key = key,
    };
    if (!txtBakeGlyph(text, font, codepoint, &glyph))
    {
        if (text->atlasWidth == text->maxAtlasSize && text->atlasHeight == text->maxAtlasSize)
        {
            txtCloseCache(text, "the atlas is full");
        }
        else
        {
            text->shouldGrow = 1;
        }
        return 0;
    }
    text->cache[slot] = glyph;
    text->cacheCount += 1;
    return &text->cache[slot];
}

void txtPrewarm(TextContext* text, TextFont* font, u32 first, u32 last)
{
    Assert(last <= 0x10FFFF); // NOTE: Also keeps codepoint += 1 from wrapping past last.
    for (u32 codepoint = first; codepoint <= last; codepoint += 1)
    {
        txtGetGlyph(text, font, codepoint);
    }
}

// NOTE: Appends a character to text->chars with its glyph and advance, and kerns the one before it. A control
// character other than '\n', or one with no glyph, adds nothing.
static void txtAddChar(TextContext* text, u32* count, u32 codepoint, f32 size, u32 color, const TextStyle* style)
{
    if (codepoint == '\t')
    {
        codepoint = ' ';
    }
    if (codepoint < ' ' && codepoint != '\n')
    {
        // NOTE: '\r' and the other control characters draw nothing.
        return;
    }
    TextChar ch =
    {
        .codepoint = codepoint,
        .size = size,
        .color = color,
    };
    if (codepoint != '\n')
    {
        ch.glyph = txtGetGlyph(text, style->font, codepoint);
        if (!ch.glyph)
        {
            return;
        }
        f32 k = ch.size / TEXT_BAKE_SIZE;
        ch.advance = ch.glyph->advance * k + style->letterSpacing * style->scale;
        TextChar* previous = *count > 0 ? &text->chars[*count - 1] : 0;
        if (previous && previous->glyph && previous->size == ch.size)
        {
            TextFont* font = style->font;
            i32 units = txtGetKernUnits(font, previous->glyph->index, ch.glyph->index);
            previous->advance += (f32)units * font->bakeScale * k;
        }
    }
    text->chars[*count] = ch;
    *count += 1;
}

// NOTE: Fills text->chars from the string, applying tags when style->markup. Returns the character count.
static u32 txtBuildChars(TextContext* text, Str32 string, const TextStyle* style, u32 maxLineCount)
{
    f32 sizes[TEXT_MAX_TAG_DEPTH + 1];
    u32 colors[TEXT_MAX_TAG_DEPTH + 1];
    u32 sizeDepth = 0;
    u32 colorDepth = 0;
    sizes[0] = style->size * style->scale;
    colors[0] = style->color;

    u32 count = 0;
    uptr at = 0;
    u32 sourceLineCount = 0;
    while (at < string.size && count < TEXT_MAX_CHARS)
    {
        if (style->markup && string.data[at] == '<')
        {
            TextTag tag = {0};
            uptr length = txtParseTag(string, at, &tag);
            b32 applied = 0;
            if (tag.type == TextTagType_Size && sizeDepth < TEXT_MAX_TAG_DEPTH)
            {
                sizeDepth += 1;
                sizes[sizeDepth] = tag.size * style->scale;
                applied = 1;
            }
            else if (tag.type == TextTagType_Color && colorDepth < TEXT_MAX_TAG_DEPTH)
            {
                colorDepth += 1;
                colors[colorDepth] = tag.color;
                applied = 1;
            }
            else if (tag.type == TextTagType_EndSize && sizeDepth > 0)
            {
                sizeDepth -= 1;
                applied = 1;
            }
            else if (tag.type == TextTagType_EndColor && colorDepth > 0)
            {
                colorDepth -= 1;
                applied = 1;
            }
            if (applied)
            {
                at += length;
                continue;
            }
        }

        u32 codepoint = string.data[at];
        txtAddChar(text, &count, codepoint, sizes[sizeDepth], colors[colorDepth], style);
        if (codepoint == '\n')
        {
            // NOTE: Wrapping can only add lines. Skip baking glyphs on source lines past the layout limit.
            sourceLineCount += 1;
            if (sourceLineCount == maxLineCount)
            {
                break;
            }
        }
        at += 1;
    }
    return count;
}

// NOTE: Splits the characters into text->lines. Returns the line count.
static u32 txtBreakLines(TextContext* text, u32 charCount, const TextStyle* style, TextBox box)
{
    TextChar* chars = text->chars;
    f32 spacing = style->letterSpacing * style->scale;
    u32 lineCount = 0;
    u32 first = 0;
    u32 maxLineCount = TEXT_MAX_LINES;
    if (box.maxLineCount && box.maxLineCount < maxLineCount)
    {
        maxLineCount = box.maxLineCount;
    }

    while (first < charCount && lineCount < maxLineCount)
    {
        // NOTE: end is one past the line's last character, next the first character of the next line.
        u32 end = first;
        u32 next = charCount;
        u32 lastSpace = 0;
        b32 hasSpace = 0;
        b32 wrapped = 0;
        b32 wasTruncated = 0;
        f32 x = 0.0f;
        while (end < charCount)
        {
            TextChar* ch = &chars[end];
            if (ch->codepoint == '\n')
            {
                next = end + 1;
                break;
            }
            b32 exceedsWidth = x + ch->advance - spacing > box.w;
            if (box.shouldTruncateToFit && exceedsWidth)
            {
                wasTruncated = 1;
                // NOTE: The rest of this source line is discarded. Resume after its newline if another line fits.
                next = end;
                while (next < charCount && chars[next].codepoint != '\n')
                {
                    next += 1;
                }
                if (next < charCount)
                {
                    next += 1;
                }
                break;
            }

            b32 space = ch->codepoint == ' ';
            // NOTE: The first character always goes on the line, however wide, so every line makes progress.
            if (style->wrap && end > first && exceedsWidth)
            {
                wrapped = 1;
                next = end;
                if (!space && hasSpace)
                {
                    end = lastSpace;
                    next = lastSpace;
                }
                break;
            }
            if (space)
            {
                lastSpace = end;
                hasSpace = 1;
            }
            x += ch->advance;
            end += 1;
        }
        if (wrapped)
        {
            // NOTE: The spaces at a wrap belong to no line.
            while (next < charCount && chars[next].codepoint == ' ')
            {
                next += 1;
            }
        }
        while (end > first && chars[end - 1].codepoint == ' ')
        {
            end -= 1;
        }

        TextLine line =
        {
            .first = first,
            .end = end,
            .stretch = wrapped && style->align == TextAlign_Justify,
        };
        for (u32 i = first; i < end; i += 1)
        {
            line.width += chars[i].advance;
            if (chars[i].codepoint == ' ')
            {
                line.spaces += 1;
            }
        }
        if (end > first)
        {
            line.width -= spacing;
        }
        // NOTE: Spaces and newlines count toward line height, except in a suffix discarded by truncation.
        u32 heightEnd = wasTruncated ? end : next;
        for (u32 i = first; i < heightEnd && i < charCount; i += 1)
        {
            line.size = fMax(line.size, chars[i].size);
        }
        text->lines[lineCount] = line;
        lineCount += 1;
        first = next;
    }
    return lineCount;
}

static void txtPushGlyph(const TextContext* text, DrawList* list, const TextChar* ch, f32 x, f32 baseline)
{
    const TextGlyph* glyph = ch->glyph;
    f32 k = ch->size / TEXT_BAKE_SIZE;
    f32 x0 = x + (f32)glyph->x0 * k;
    f32 y0 = baseline + (f32)glyph->y0 * k;
    f32 x1 = x0 + (f32)glyph->w * k;
    f32 y1 = y0 + (f32)glyph->h * k;
    f32 texelWidth = 1.0f / (f32)text->atlasWidth;
    f32 texelHeight = 1.0f / (f32)text->atlasHeight;
    f32 u0 = (f32)glyph->atlasX * texelWidth;
    f32 v0 = (f32)glyph->atlasY * texelHeight;
    f32 u1 = (f32)(glyph->atlasX + glyph->w) * texelWidth;
    f32 v1 = (f32)(glyph->atlasY + glyph->h) * texelHeight;
    DrawVertex vertices[4] =
    {
        {.position = MakeVector2(x0, y0), .uv = MakeVector2(u0, v0), .color = ch->color},
        {.position = MakeVector2(x1, y0), .uv = MakeVector2(u1, v0), .color = ch->color},
        {.position = MakeVector2(x1, y1), .uv = MakeVector2(u1, v1), .color = ch->color},
        {.position = MakeVector2(x0, y1), .uv = MakeVector2(u0, v1), .color = ch->color},
    };
    u32 indices[6] = {0, 1, 2, 0, 2, 3};
    rListPush(list, vertices, 4, indices, 6);
}

// NOTE: Lays out and draws the charCount characters in text->chars; see txtDraw.
static Vector2 txtLayout(TextContext* text, DrawList* list, DrawRect clip, u32 charCount, const TextStyle* style, TextBox box)
{
    Vector2 size = {0};
    TextFont* font = style->font;
    u32 lineCount = txtBreakLines(text, charCount, style, box);
    f32 lineHeight = style->lineHeight > 0.0f ? style->lineHeight : 1.0f;
    for (u32 i = 0; i < lineCount; i += 1)
    {
        size.x = fMax(size.x, text->lines[i].width);
        size.y += text->lines[i].size * font->lineHeight * lineHeight;
    }
    if (!list)
    {
        return size;
    }

    if (box.shouldTruncateToFit && (size.y > box.h || clip.x0 >= clip.x1 || clip.y0 >= clip.y1))
    {
        return size;
    }

    f32 y = box.y;
    if (style->valign == TextVAlign_Center)
    {
        y += 0.5f * (box.h - size.y);
    }
    else if (style->valign == TextVAlign_Bottom)
    {
        y += box.h - size.y;
    }
    rListSetState(list, clip, text->texture, DrawShader_DistanceField);
    for (u32 i = 0; i < lineCount; i += 1)
    {
        TextLine* line = &text->lines[i];
        f32 height = line->size * font->lineHeight * lineHeight;
        // NOTE: The line's extra height (line gap and lineHeight) goes half above, half below. The baseline is rounded
        // to a pixel so small text doesn't blur vertically.
        f32 textHeight = line->size * (font->ascent + font->descent);
        f32 baseline = fFloor(y + 0.5f * (height - textHeight) + line->size * font->ascent + 0.5f);
        f32 slack = box.w - line->width;
        f32 x = box.x;
        if (style->align == TextAlign_Center)
        {
            x += 0.5f * slack;
        }
        else if (style->align == TextAlign_Right)
        {
            x += slack;
        }
        f32 stretch = 0.0f;
        if (line->stretch && line->spaces > 0)
        {
            stretch = slack / (f32)line->spaces;
        }
        for (u32 j = line->first; j < line->end; j += 1)
        {
            TextChar* ch = &text->chars[j];
            if (ch->glyph->w > 0)
            {
                txtPushGlyph(text, list, ch, x, baseline);
            }
            x += ch->advance;
            if (ch->codepoint == ' ')
            {
                x += stretch;
            }
        }
        y += height;
    }
    return size;
}

Vector2 txtDraw(TextContext* text, DrawList* list, DrawRect clip, Str32 string, const TextStyle* style, TextBox box)
{
    Vector2 size = {0};
    if (!style->font)
    {
        return size;
    }
    u32 charCount = txtBuildChars(text, string, style, box.maxLineCount);
    return txtLayout(text, list, clip, charCount, style, box);
}

f32 txtWidth(TextContext* text, Str32 string, const TextStyle* style)
{
    if (!style->font)
    {
        return 0.0f;
    }
    TextStyle plain = *style;
    plain.markup = 0;
    u32 charCount = txtBuildChars(text, string, &plain, 0);
    f32 width = 0.0f;
    for (u32 i = 0; i < charCount; i += 1)
    {
        width += text->chars[i].advance;
    }
    return width;
}

#undef MM_SCOPE_NAME
