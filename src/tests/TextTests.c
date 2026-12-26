// Text: UTF-8, markup, glyph cache, line breaking and alignment (Text.c). The fonts come from assets/fonts, so the
// runner must start in the repo root (build.bat does).

static u8 g_TestTextMemory[Megabytes(8)];
static MemoryStack g_TestTextStack; // NOTE: Over g_TestTextMemory.
static u8 g_TestTemporaryMemory[Megabytes(4)]; // NOTE: Roboto's kerning grid takes 3.3 MB.
static u8 g_TestFontBytes[Megabytes(1)];
static uptr g_TestFontUsed;
static DrawList g_TestTextList;
static TextFont* g_TestRoboto;
static TextFont* g_TestNeucha;

// NOTE: Returns no data when the file can't be opened.
static Str8 testReadFont(const char* path)
{
    Str8 bytes = {0};
    FILE* file = fopen(path, "rb");
    if (!file)
    {
        return bytes;
    }
    u8* data = g_TestFontBytes + g_TestFontUsed;
    uptr size = fread(data, 1, sizeof(g_TestFontBytes) - g_TestFontUsed, file);
    fclose(file);
    g_TestFontUsed += size;
    bytes.data = data;
    bytes.size = size;
    return bytes;
}

static TextFont* testAddFont(TextContext* text, Str8 bytes)
{
    MemoryStack temporary = mmStackCreate(g_TestTemporaryMemory, sizeof(g_TestTemporaryMemory));
    TextFont* font = txtAddFont(text, bytes, &g_TestTextStack, &temporary);
    ExpectEq(temporary.used, 0);
    return font;
}

// NOTE: A new context with Roboto and Neucha for every test.
static TextContext* testText(void)
{
    g_TestTextStack = mmStackCreate(g_TestTextMemory, sizeof(g_TestTextMemory));
    TextContext* text = txtCreate(&g_TestTextStack);
    g_TestFontUsed = 0;
    if (!text)
    {
        return 0;
    }
    g_TestRoboto = testAddFont(text, testReadFont("assets/fonts/Roboto-Medium.ttf"));
    g_TestNeucha = testAddFont(text, testReadFont("assets/fonts/Neucha-Regular.ttf"));
    if (!g_TestRoboto || !g_TestNeucha)
    {
        return 0;
    }
    return text;
}

static TextStyle testTextStyle(void)
{
    TextStyle style =
    {
        .font = g_TestRoboto,
        .size = 20.0f,
        .color = DrawColor(255, 255, 255, 255),
        .scale = 1.0f,
    };
    return style;
}

static TextBox testTextBox(f32 w, f32 h)
{
    TextBox box =
    {
        .x = 100.0f,
        .y = 50.0f,
        .w = w,
        .h = h,
    };
    return box;
}

static DrawRect testTextClip(void)
{
    DrawRect clip =
    {
        .x1 = 4000,
        .y1 = 4000,
    };
    return clip;
}

// NOTE: UTF-8 test text as UTF-32, in a static buffer that the next call reuses.
static b32 testStr32Is(const u32* chars, uptr size, Str32 expected)
{
    return size == expected.size && memcmp(chars, expected.data, size * sizeof(u32)) == 0;
}

static Vector2 testMeasure(TextContext* text, Str32 string, const TextStyle* style, f32 width)
{
    return txtDraw(text, 0, testTextClip(), string, style, testTextBox(width, 0.0f));
}

// NOTE: Draws into g_TestTextList and returns how many glyph quads it pushed.
static u32 testDraw(TextContext* text, Str32 string, const TextStyle* style, TextBox box)
{
    rListReset(&g_TestTextList, testTextClip());
    txtDraw(text, &g_TestTextList, testTextClip(), string, style, box);
    return g_TestTextList.vertexCount / 4;
}

static DrawVertex* testQuad(u32 index)
{
    // NOTE: Vertices 0..3 of a quad: top-left, top-right, bottom-right, bottom-left.
    return &g_TestTextList.vertices[index * 4];
}

static b32 testNear(f32 a, f32 b)
{
    return fAbs(a - b) < 0.01f;
}

static uptr testParseTag(Str32 string, TextTag* tag)
{
    *tag = (TextTag){0};
    return txtParseTag(string, 0, tag);
}

Test(TextParseTag)
{
    TextTag tag;
    ExpectEq(testParseTag(Str32Lit("<size=20>x"), &tag), 9);
    ExpectEq(tag.type, TextTagType_Size);
    Expect(tag.size == 20.0f);
    ExpectEq(testParseTag(Str32Lit("<color=#ff8040>"), &tag), 15);
    ExpectEq(tag.type, TextTagType_Color);
    ExpectEq(tag.color, DrawColor(0xff, 0x80, 0x40, 0xff));
    ExpectEq(testParseTag(Str32Lit("<color=#FF804080>"), &tag), 17);
    ExpectEq(tag.color, DrawColor(0xff, 0x80, 0x40, 0x80));
    ExpectEq(testParseTag(Str32Lit("</size>"), &tag), 7);
    ExpectEq(tag.type, TextTagType_EndSize);
    ExpectEq(testParseTag(Str32Lit("</color>"), &tag), 8);
    ExpectEq(tag.type, TextTagType_EndColor);

    // NOTE: Not tags: these are drawn as text.
    ExpectEq(testParseTag(Str32Lit("<size=abc>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<size=0>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<size=401>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<size=>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<color=#ff80>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<color=#gg8040>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<bold>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<size=20"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<size=2<size=20>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("a < b"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("</>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("< size=20>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<SIZE=20>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<size=20 >"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<size=-5>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<size=1000>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<color=ff8040>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("<color=#ff80401>"), &tag), 0);
    ExpectEq(testParseTag(Str32Lit("</size"), &tag), 0);

    // NOTE: The limits are in; the tag ends at the first '>'.
    ExpectEq(testParseTag(Str32Lit("<size=1>"), &tag), 8);
    Expect(tag.size == 1.0f);
    ExpectEq(testParseTag(Str32Lit("<size=400>>"), &tag), 10);
    Expect(tag.size == 400.0f);
    ExpectEq(testParseTag(Str32Lit("<size=007>"), &tag), 10);
    Expect(tag.size == 7.0f);
}

// NOTE: Draws with markup and returns the quad count, the glyphs that survived the tags.
static u32 testDrawMarkup(TextContext* text, Str32 string)
{
    TextStyle style = testTextStyle();
    style.markup = 1;
    return testDraw(text, string, &style, testTextBox(2000.0f, 100.0f));
}

Test(TextMarkupNesting)
{
    TextContext* text = testText();
    Require(text);
    u32 red = DrawColor(255, 0, 0, 255);
    u32 blue = DrawColor(0, 0, 255, 255);
    u32 white = testTextStyle().color;

    // NOTE: Nested colors pop back one level at a time.
    Require(testDrawMarkup(text, Str32Lit("<color=#ff0000>a<color=#0000ff>b</color>c</color>d")) == 4);
    ExpectEq(testQuad(0)->color, red);
    ExpectEq(testQuad(1)->color, blue);
    ExpectEq(testQuad(2)->color, red);
    ExpectEq(testQuad(3)->color, white);

    // NOTE: Size and color stacks are separate: closing a color doesn't touch the size.
    Require(testDrawMarkup(text, Str32Lit("<size=40><color=#ff0000>x</color>x</size>x")) == 3);
    f32 big = testQuad(0)[3].position.y - testQuad(0)[0].position.y;
    Expect(testNear(testQuad(1)[3].position.y - testQuad(1)[0].position.y, big));
    ExpectEq(testQuad(1)->color, white);
    Expect(testQuad(2)[3].position.y - testQuad(2)[0].position.y < big);

    // NOTE: An unclosed tag lasts to the end; a bad tag is text and changes nothing.
    Require(testDrawMarkup(text, Str32Lit("<color=#ff0000>ab")) == 2);
    ExpectEq(testQuad(1)->color, red);
    ExpectEq(testDrawMarkup(text, Str32Lit("<color=#red>a")), 13);
    ExpectEq(testQuad(12)->color, white);

    // NOTE: 16 levels nest; the 17th is drawn as text.
    Str32 tag = Str32Lit("<size=9>");
    u32 deep[512];
    Str32 string =
    {
        .data = deep,
    };
    for (u32 i = 0; i < 17; i += 1)
    {
        memcpy(deep + string.size, tag.data, tag.size * sizeof(u32));
        string.size += tag.size;
    }
    deep[string.size] = 'x';
    string.size += 1;
    ExpectEq(testDrawMarkup(text, string), 9);
}

Test(TextMarkup)
{
    TextContext* text = testText();
    Require(text);
    TextStyle style = testTextStyle();
    style.markup = 1;
    TextBox box = testTextBox(1000.0f, 100.0f);

    // NOTE: The tags draw nothing; the sized letter is twice as tall, the colored one red, and the style comes back.
    Require(testDraw(text, Str32Lit("x<size=40><color=#ff0000>x</color></size>x"), &style, box) == 3);
    f32 small = testQuad(0)[3].position.y - testQuad(0)[0].position.y;
    f32 big = testQuad(1)[3].position.y - testQuad(1)[0].position.y;
    Expect(testNear(big, 2.0f * small));
    ExpectEq(testQuad(0)->color, style.color);
    ExpectEq(testQuad(1)->color, DrawColor(255, 0, 0, 255));
    ExpectEq(testQuad(2)->color, style.color);
    Expect(testNear(testQuad(2)[3].position.y - testQuad(2)[0].position.y, small));

    // NOTE: The sizes share a baseline: the bottoms of the two x's line up.
    Expect(fAbs(testQuad(0)[3].position.y - testQuad(1)[3].position.y) < 2.0f * TEXT_SDF_PADDING * 40.0f / TEXT_BAKE_SIZE);

    // NOTE: A closing tag with nothing open, and markup turned off, are text.
    ExpectEq(testDraw(text, Str32Lit("</size>x"), &style, box), 8);
    style.markup = 0;
    ExpectEq(testDraw(text, Str32Lit("<size=40>x"), &style, box), 10);
}

Test(TextGlyphCache)
{
    TextContext* text = testText();
    Require(text);
    TextStyle style = testTextStyle();
    txtBeginFrame(text);
    testMeasure(text, Str32Lit("abcabc"), &style, 1000.0f);
    ExpectEq(text->cacheCount, 3);
    ExpectEq(txtEndFrame(text), 0);

    // NOTE: Only a new glyph is uploaded, and only its pixels.
    g_TestUploadCount = 0;
    txtBeginFrame(text);
    testMeasure(text, Str32Lit("abc"), &style, 1000.0f);
    ExpectEq(txtEndFrame(text), 0);
    ExpectEq(g_TestUploadCount, 0);
    txtBeginFrame(text);
    testMeasure(text, Str32Lit("d"), &style, 1000.0f);
    ExpectEq(txtEndFrame(text), 0);
    ExpectEq(g_TestUploadCount, 1);
    const TextGlyph* glyph = txtGetGlyph(text, g_TestRoboto, 'd');
    Require(glyph);
    ExpectEq(g_TestUploadRect.x0, glyph->atlasX);
    ExpectEq(g_TestUploadRect.y0, glyph->atlasY);
    ExpectEq(g_TestUploadRect.x1, glyph->atlasX + glyph->w);
    ExpectEq(g_TestUploadRect.y1, glyph->atlasY + glyph->h);
}

#define TEST_ATLAS_WIDTH 512
#define TEST_ATLAS_HEIGHT 64
#define TEST_MAX_ATLAS_HEIGHT 512

// NOTE: testText with a small atlas, so a few hundred glyphs walk through every size.
static TextContext* testTextWithSmallAtlas(void)
{
    TextContext* text = testText();
    if (!text)
    {
        return 0;
    }
    rDestroyTexture(text->texture);
    text->texture = rCreateGrowableAtlas("font atlas", TEST_ATLAS_WIDTH, TEST_ATLAS_HEIGHT, TEST_MAX_ATLAS_HEIGHT);
    text->atlasWidth = TEST_ATLAS_WIDTH;
    text->atlasHeight = TEST_ATLAS_HEIGHT;
    return text;
}

// NOTE: Bakes Roboto's glyphs from firstCodepoint on until one doesn't fit, and returns that one's codepoint.
static u32 testFillAtlas(TextContext* text, u32 firstCodepoint)
{
    u32 codepoint = firstCodepoint;
    while (txtGetGlyph(text, g_TestRoboto, codepoint))
    {
        codepoint += 1;
    }
    return codepoint;
}

// NOTE: Grows the atlas to its largest size and fills it. Returns the first codepoint that didn't fit.
static u32 testFillLargestAtlas(TextContext* text)
{
    u32 codepoint = '!';
    while (!text->isClosed)
    {
        txtBeginFrame(text);
        codepoint = testFillAtlas(text, codepoint);
        txtEndFrame(text);
    }
    return codepoint;
}

// NOTE: Every cached glyph (all Roboto) has its own pixels in the atlas, apart from the others.
static void testExpectGlyphsInAtlas(TextContext* text)
{
    static u8 isTaken[TEST_MAX_ATLAS_HEIGHT][TEST_ATLAS_WIDTH];
    memset(isTaken, 0, sizeof(isTaken));
    f32 distanceScale = (f32)TEXT_SDF_ON_EDGE / (f32)TEXT_SDF_PADDING;
    const u8* atlasPixels = g_TestTextureStore.slots[text->texture].atlasPixels;
    u32 glyphCount = 0;
    for (u32 slot = 0; slot < TEXT_CACHE_SIZE; slot += 1)
    {
        TextGlyph* glyph = &text->cache[slot];
        if (glyph->key == 0)
        {
            continue;
        }
        glyphCount += 1;
        MemoryStackMark mark = _mmStackGetMark(&text->scratch, "Tests", 0);
        int w = 0;
        int h = 0;
        u8* sdf = stbtt_GetGlyphSDF(&g_TestRoboto->info, g_TestRoboto->bakeScale, glyph->index, TEXT_SDF_PADDING,
                                    TEXT_SDF_ON_EDGE, distanceScale, &w, &h, 0, 0);
        ExpectEq(glyph->w, w);
        ExpectEq(glyph->h, h);
        // NOTE: One pixel more than the glyph: the gap is its own too.
        Require(glyph->atlasX + w < text->atlasWidth && glyph->atlasY + h < text->atlasHeight);
        for (i32 y = 0; sdf && y <= h; y += 1)
        {
            const u8* row = atlasPixels + (glyph->atlasY + y) * text->atlasWidth + glyph->atlasX;
            for (i32 x = 0; x <= w; x += 1)
            {
                b32 isGap = x == w || y == h;
                u8 expected = isGap ? 0 : sdf[y * w + x];
                Require(row[x] == expected);
                Require(!isTaken[glyph->atlasY + y][glyph->atlasX + x]);
                isTaken[glyph->atlasY + y][glyph->atlasX + x] = 1;
            }
        }
        mmStackRewind(&text->scratch, mark);
    }
    ExpectEq(glyphCount, text->cacheCount);
}

Test(TextAtlasGrows)
{
    TextContext* text = testTextWithSmallAtlas();
    Require(text);
    TextStyle style = testTextStyle();
    TextBox box = testTextBox(1000.0f, 100.0f);
    const TextGlyph* first = txtGetGlyph(text, g_TestRoboto, '!');
    Require(first);
    TextGlyph firstBefore = *first;

    u32 heights[] = {128, 256, 512};
    u32 codepoint = '!';
    for (u32 i = 0; i < ArrayCount(heights); i += 1)
    {
        txtBeginFrame(text);
        codepoint = testFillAtlas(text, codepoint);
        // NOTE: Not mid-frame: quads already drawn hold UVs for the old size.
        u32 texture = text->texture;
        i32 oldHeight = text->atlasHeight;
        u32 oldCount = text->cacheCount;
        ExpectEq(txtEndFrame(text), 1);
        ExpectEq(text->atlasHeight, oldHeight);

        txtBeginFrame(text);
        TextCacheInfo info = txtGetCacheInfo(text);
        ExpectEq(info.atlasWidth, TEST_ATLAS_WIDTH);
        ExpectEq(info.atlasHeight, heights[i]);
        ExpectEq(info.glyphCount, oldCount);
        Expect(!info.isClosed);
        ExpectEq(text->texture, texture);
        ExpectEq(rGetTexture(texture)->height, heights[i]);

        // NOTE: The glyph from before the step keeps its entry; its UVs use the new size.
        Expect(txtGetGlyph(text, g_TestRoboto, '!') == first);
        Expect(memcmp(first, &firstBefore, sizeof(TextGlyph)) == 0);
        Require(testDraw(text, Str32Lit("!"), &style, box) == 1);
        Expect(testQuad(0)[2].uv.x == (f32)(first->atlasX + first->w) / (f32)TEST_ATLAS_WIDTH);
        Expect(testQuad(0)[2].uv.y == (f32)(first->atlasY + first->h) / (f32)heights[i]);

        // NOTE: The glyph that didn't fit does now.
        Expect(txtGetGlyph(text, g_TestRoboto, codepoint));
        ExpectEq(txtEndFrame(text), 0);
        testExpectGlyphsInAtlas(text);
    }
}

static u32 g_TestBakeCount;

static void testCountBakes(const MemoryStack* stack, const char* subsystem, const char* name, uptr used)
{
    (void)stack;
    (void)subsystem;
    (void)used;
    if (name && strcmp(name, "glyph scratch") == 0)
    {
        g_TestBakeCount += 1;
    }
}

// NOTE: After the cache closed: "!" from before draws, a new glyph is skipped without a bake and asks for no frame.
static void testExpectClosedCache(TextContext* text, Str32 newGlyph)
{
    TextStyle style = testTextStyle();
    TextBox box = testTextBox(1000.0f, 100.0f);
    Expect(txtGetCacheInfo(text).isClosed);
    u32 glyphCount = text->cacheCount;
    u32 texture = text->texture;
    MemoryScopeHooks oldHooks = g_MemoryScopeHooks;
    g_MemoryScopeHooks.onMark = testCountBakes;
    g_TestBakeCount = 0;
    for (u32 frame = 0; frame < 2; frame += 1)
    {
        txtBeginFrame(text);
        ExpectEq(testDraw(text, Str32Lit("!"), &style, box), 1);
        ExpectEq(testDraw(text, newGlyph, &style, box), 0);
        ExpectEq(txtEndFrame(text), 0);
    }
    g_MemoryScopeHooks = oldHooks;
    ExpectEq(g_TestBakeCount, 0);
    ExpectEq(text->cacheCount, glyphCount);
    ExpectEq(text->texture, texture);
}

Test(TextFullAtlasClosesCache)
{
    TextContext* text = testTextWithSmallAtlas();
    Require(text);
    u32 skipped = testFillLargestAtlas(text);
    ExpectEq(text->atlasHeight, TEST_MAX_ATLAS_HEIGHT);
    Str32 newGlyph =
    {
        .data = &skipped,
        .size = 1,
    };
    testExpectClosedCache(text, newGlyph);
    testExpectGlyphsInAtlas(text);
}

Test(TextFullTableClosesCache)
{
    TextContext* text = testText();
    Require(text);
    Require(txtGetGlyph(text, g_TestRoboto, '!'));
    text->cacheCount = TEXT_CACHE_LIMIT;
    txtBeginFrame(text);
    Expect(!txtGetGlyph(text, g_TestRoboto, 'd'));
    ExpectEq(txtEndFrame(text), 0);
    ExpectEq(text->atlasHeight, TEXT_ATLAS_HEIGHT);
    testExpectClosedCache(text, Str32Lit("d"));
}

Test(TextFailedGrowthClosesCache)
{
    TextContext* text = testTextWithSmallAtlas();
    Require(text);
    txtBeginFrame(text);
    u32 skipped = testFillAtlas(text, '!');
    ExpectEq(txtEndFrame(text), 1);

    Str32 newGlyph =
    {
        .data = &skipped,
        .size = 1,
    };
    g_TestFailPageCommit = 1;
    txtBeginFrame(text);
    g_TestFailPageCommit = 0;
    ExpectEq(txtEndFrame(text), 0);
    ExpectEq(text->atlasHeight, TEST_ATLAS_HEIGHT);
    testExpectClosedCache(text, newGlyph);
}

Test(TextPrewarm)
{
    TextContext* text = testText();
    Require(text);
    txtPrewarm(text, g_TestRoboto, ' ', '~');
    ExpectEq(text->cacheCount, 95);

    // NOTE: Drawing prewarmed characters bakes nothing new.
    TextStyle style = testTextStyle();
    txtBeginFrame(text);
    testMeasure(text, Str32Lit("Hello, world! {123} ~"), &style, 1000.0f);
    ExpectEq(text->cacheCount, 95);
    ExpectEq(txtEndFrame(text), 0);
}

Test(TextFonts)
{
    TextContext* text = testText();
    Require(text);
    TextStyle style = testTextStyle();
    f32 roboto = testMeasure(text, Str32Lit("hello"), &style, 1000.0f).x;
    style.font = g_TestNeucha;
    f32 neucha = testMeasure(text, Str32Lit("hello"), &style, 1000.0f).x;
    Expect(roboto != neucha);

    // NOTE: The same codepoint in two fonts is two glyphs.
    ExpectEq(text->cacheCount, 8);
    const TextGlyph* a = txtGetGlyph(text, g_TestRoboto, 'h');
    const TextGlyph* b = txtGetGlyph(text, g_TestNeucha, 'h');
    Require(a && b);
    Expect(a != b);
    ExpectEq(text->cacheCount, 8);

    // NOTE: A codepoint the font lacks draws its missing glyph, index 0, which still takes space.
    const TextGlyph* missing = txtGetGlyph(text, g_TestRoboto, 0x4F60);
    Require(missing);
    ExpectEq(missing->index, 0);
    Expect(missing->advance > 0.0f);

    // NOTE: No font draws nothing.
    style.font = 0;
    Expect(testMeasure(text, Str32Lit("hello"), &style, 1000.0f).x == 0.0f);
}

// NOTE: Every glyph pair kerns as stb_truetype says. Returns how many pairs kern at all.
static u32 testExpectKerningMatches(TextFont* font)
{
    u32 kernedPairCount = 0;
    u32 wrongPairCount = 0;
    for (i32 left = 0; left < font->info.numGlyphs; left += 1)
    {
        for (i32 right = 0; right < font->info.numGlyphs; right += 1)
        {
            i32 expected = stbtt_GetGlyphKernAdvance(&font->info, left, right);
            kernedPairCount += expected != 0;
            wrongPairCount += txtGetKernUnits(font, left, right) != expected;
        }
    }
    ExpectEq(wrongPairCount, 0);
    return kernedPairCount;
}

Test(TextKerningMatchesFont)
{
    TextContext* text = testText();
    Require(text);
    Expect(testExpectKerningMatches(g_TestRoboto) > 0);
    Expect(testExpectKerningMatches(g_TestNeucha) > 0);

    // NOTE: The layout applies it, with the pair the right way round: "LT" kerns differently from "TL".
    TextStyle style = testTextStyle();
    const TextGlyph* l = txtGetGlyph(text, g_TestRoboto, 'L');
    const TextGlyph* t = txtGetGlyph(text, g_TestRoboto, 'T');
    Require(l && t);
    i32 units = stbtt_GetGlyphKernAdvance(&g_TestRoboto->info, l->index, t->index);
    Expect(units != stbtt_GetGlyphKernAdvance(&g_TestRoboto->info, t->index, l->index));
    f32 bakedWidth = l->advance + t->advance + (f32)units * g_TestRoboto->bakeScale;
    Expect(testNear(txtWidth(text, Str32Lit("LT"), &style), bakedWidth * style.size / TEXT_BAKE_SIZE));
}

// NOTE: The table directory entry of a font file: tag, checksum, offset, length. 0 when the font lacks the table.
static u8* testFindFontTable(Str8 font, const char* tag)
{
    u32 tableCount = (u32)font.data[4] << 8 | font.data[5];
    for (u32 i = 0; i < tableCount; i += 1)
    {
        u8* entry = font.data + 12 + i * 16;
        if (memcmp(entry, tag, 4) == 0)
        {
            return entry;
        }
    }
    return 0;
}

// NOTE: The font has no kerning table and took no permanent memory, but "LT" draws, as wide as its two advances.
static void testExpectNoKerning(TextContext* text, TextFont* font, uptr permanentUsedBefore)
{
    Expect(!font->kernLeftClasses && !font->kernRightClasses && !font->kernValues);
    ExpectEq(g_TestTextStack.used, permanentUsedBefore);
    TextStyle style = testTextStyle();
    style.font = font;
    ExpectEq(testDraw(text, Str32Lit("LT"), &style, testTextBox(1000.0f, 100.0f)), 2);
    f32 advances = txtWidth(text, Str32Lit("L"), &style) + txtWidth(text, Str32Lit("T"), &style);
    Expect(testNear(txtWidth(text, Str32Lit("LT"), &style), advances));
}

Test(TextKerningGlyphLimit)
{
    TextContext* text = testText();
    Require(text);
    Str8 roboto = testReadFont("assets/fonts/Roboto-Medium.ttf");
    Require(roboto.data);
    u8* entry = testFindFontTable(roboto, "maxp");
    Require(entry);
    // NOTE: maxp holds the glyph count, big-endian, 4 bytes in.
    u32 tableOffset = (u32)entry[8] << 24 | (u32)entry[9] << 16 | (u32)entry[10] << 8 | entry[11];
    u32 glyphCount = TEXT_MAX_KERN_GLYPHS + 1;
    roboto.data[tableOffset + 4] = (u8)(glyphCount >> 8);
    roboto.data[tableOffset + 5] = (u8)glyphCount;

    uptr permanentUsed = g_TestTextStack.used;
    TextFont* font = testAddFont(text, roboto);
    Require(font);
    ExpectEq(font->info.numGlyphs, glyphCount);
    testExpectNoKerning(text, font, permanentUsed);
}

Test(TextKerningNoTables)
{
    TextContext* text = testText();
    Require(text);
    Str8 roboto = testReadFont("assets/fonts/Roboto-Medium.ttf");
    Require(roboto.data);
    u8* entry = testFindFontTable(roboto, "GPOS");
    Require(entry);
    entry[0] = 'X';

    uptr permanentUsed = g_TestTextStack.used;
    TextFont* font = testAddFont(text, roboto);
    Require(font);
    testExpectNoKerning(text, font, permanentUsed);
}

Test(TextKerningOutOfMemory)
{
    TextContext* text = testText();
    Require(text);
    Str8 neucha = testReadFont("assets/fonts/Neucha-Regular.ttf");
    Require(neucha.data);

    // NOTE: No room for the grid.
    MemoryStack smallTemporary = mmStackCreate(g_TestTemporaryMemory, Kilobytes(64));
    uptr permanentUsed = g_TestTextStack.used;
    TextFont* font = txtAddFont(text, neucha, &g_TestTextStack, &smallTemporary);
    Require(font);
    ExpectEq(smallTemporary.used, 0);
    testExpectNoKerning(text, font, permanentUsed);

    // NOTE: Room for the classes (285 glyphs, 570 bytes each) but not for the values.
    uptr stackSize = g_TestTextStack.size;
    g_TestTextStack.size = g_TestTextStack.used + Kilobytes(2);
    font = testAddFont(text, neucha);
    g_TestTextStack.size = stackSize;
    Require(font);
    testExpectNoKerning(text, font, permanentUsed);
}

Test(TextLines)
{
    TextContext* text = testText();
    Require(text);
    TextStyle style = testTextStyle();
    Vector2 one = testMeasure(text, Str32Lit("hello world"), &style, 1000.0f);
    Expect(one.x > 0.0f && one.y > 0.0f);
    ExpectEq(testMeasure(text, Str32Lit(""), &style, 1000.0f).y, 0);

    // NOTE: '\n' breaks; an empty line between keeps its height. Without wrap a narrow box changes nothing.
    Expect(testNear(testMeasure(text, Str32Lit("hello\nworld"), &style, 1000.0f).y, 2.0f * one.y));
    Expect(testNear(testMeasure(text, Str32Lit("hello\n\nworld"), &style, 1000.0f).y, 3.0f * one.y));
    Expect(testNear(testMeasure(text, Str32Lit("hello world"), &style, 10.0f).y, one.y));

    // NOTE: Wrapping breaks at the space and drops it; a word wider than the box breaks between characters.
    style.wrap = 1;
    Vector2 hello = testMeasure(text, Str32Lit("hello"), &style, 1000.0f);
    f32 widest = fMax(hello.x, testMeasure(text, Str32Lit("world"), &style, 1000.0f).x);
    Vector2 wrapped = testMeasure(text, Str32Lit("hello world"), &style, widest + 1.0f);
    Expect(testNear(wrapped.y, 2.0f * one.y));
    Expect(testNear(wrapped.x, widest));
    Vector2 split = testMeasure(text, Str32Lit("hello"), &style, 0.5f * hello.x);
    Expect(split.y >= 2.0f * one.y - 0.01f);
    Expect(split.x <= 0.5f * hello.x);

    // NOTE: Line height scales every line; letter spacing adds between characters, not after the last.
    style.wrap = 0;
    style.lineHeight = 2.0f;
    Expect(testNear(testMeasure(text, Str32Lit("hello\nworld"), &style, 1000.0f).y, 4.0f * one.y));
    style.lineHeight = 0.0f;
    style.letterSpacing = 3.0f;
    Expect(testNear(testMeasure(text, Str32Lit("hello"), &style, 1000.0f).x, hello.x + 4.0f * 3.0f));

    // NOTE: Scale multiplies everything: size, letter spacing, line height.
    style.scale = 2.0f;
    Vector2 scaled = testMeasure(text, Str32Lit("hello"), &style, 1000.0f);
    Expect(testNear(scaled.x, 2.0f * (hello.x + 4.0f * 3.0f)));
    Expect(testNear(scaled.y, 2.0f * one.y));
}

Test(TextAlign)
{
    TextContext* text = testText();
    Require(text);
    TextStyle style = testTextStyle();
    TextBox box = testTextBox(400.0f, 300.0f);
    f32 width = testMeasure(text, Str32Lit("hello"), &style, 1000.0f).x;
    f32 height = testMeasure(text, Str32Lit("hello"), &style, 1000.0f).y;

    Require(testDraw(text, Str32Lit("hello"), &style, box) == 5);
    f32 left = testQuad(0)->position.x;
    f32 top = testQuad(0)->position.y;
    style.align = TextAlign_Center;
    style.valign = TextVAlign_Center;
    testDraw(text, Str32Lit("hello"), &style, box);
    Expect(testNear(testQuad(0)->position.x - left, 0.5f * (box.w - width)));
    Expect(fAbs(testQuad(0)->position.y - top - 0.5f * (box.h - height)) <= 1.0f); // NOTE: The baseline is rounded to a pixel.
    style.align = TextAlign_Right;
    style.valign = TextVAlign_Bottom;
    testDraw(text, Str32Lit("hello"), &style, box);
    Expect(testNear(testQuad(0)->position.x - left, box.w - width));
    Expect(fAbs(testQuad(0)->position.y - top - (box.h - height)) <= 1.0f);

    // NOTE: Justify stretches a wrapped line to the box width: the last glyph of the first line moves right by the
    // slack. The paragraph's last line stays left-aligned.
    style.wrap = 1;
    style.valign = TextVAlign_Top;
    style.align = TextAlign_Left;
    f32 firstLine = testMeasure(text, Str32Lit("aa bb cc"), &style, 1000.0f).x;
    box.w = firstLine + 0.5f * testMeasure(text, Str32Lit("dd"), &style, 1000.0f).x;
    Require(testDraw(text, Str32Lit("aa bb cc dd"), &style, box) == 8);
    f32 leftCc = testQuad(5)->position.x;
    f32 leftBb = testQuad(2)->position.x;
    f32 leftDd = testQuad(6)->position.x;
    style.align = TextAlign_Justify;
    testDraw(text, Str32Lit("aa bb cc dd"), &style, box);
    f32 slack = box.w - firstLine;
    Expect(testNear(testQuad(5)->position.x - leftCc, slack));
    Expect(testNear(testQuad(2)->position.x - leftBb, 0.5f * slack));
    Expect(testNear(testQuad(6)->position.x, leftDd));
}

Test(TextClip)
{
    TextContext* text = testText();
    Require(text);
    TextStyle style = testTextStyle();
    TextBox box = testTextBox(1000.0f, 0.0f);
    Require(testDraw(text, Str32Lit("aaaaaaaaaa"), &style, box) == 10);
    DrawVertex third = *testQuad(2);
    DrawVertex sixth = *testQuad(5);

    // NOTE: Between the second letter's right edge and the seventh's left: the four between are drawn, also where the
    // clip cuts them. Neighbor quads overlap by their padding.
    DrawRect clip = testTextClip();
    clip.x0 = (i32)fCeil(testQuad(1)[1].position.x);
    clip.x1 = (i32)fFloor(testQuad(6)->position.x);
    rListReset(&g_TestTextList, testTextClip());
    Vector2 size = txtDraw(text, &g_TestTextList, clip, Str32Lit("aaaaaaaaaa"), &style, box);
    ExpectEq(g_TestTextList.vertexCount / 4, 4);
    Expect(testNear(testQuad(0)->position.x, third.position.x));
    Expect(testNear(testQuad(3)->position.x, sixth.position.x));
    Expect(testNear(size.x, testMeasure(text, Str32Lit("aaaaaaaaaa"), &style, 1000.0f).x));

    // NOTE: Three lines, the clip covers only the second.
    f32 lineHeight = testMeasure(text, Str32Lit("a"), &style, 1000.0f).y;
    clip = testTextClip();
    clip.y0 = (i32)(box.y + 1.2f * lineHeight);
    clip.y1 = (i32)(box.y + 1.8f * lineHeight);
    rListReset(&g_TestTextList, testTextClip());
    txtDraw(text, &g_TestTextList, clip, Str32Lit("a\naa\na"), &style, box);
    ExpectEq(g_TestTextList.vertexCount / 4, 2);
}

static f32 testWidth(TextContext* text, Str32 string, const TextStyle* style)
{
    return txtWidth(text, string, style);
}

Test(TextWidth)
{
    TextContext* text = testText();
    Require(text);
    TextStyle style = testTextStyle();
    // NOTE: The same width as a layout of the line, but trailing spaces count: a caret after them must move.
    f32 hello = testWidth(text, Str32Lit("hello"), &style);
    Expect(testNear(hello, testMeasure(text, Str32Lit("hello"), &style, 1000.0f).x));
    Expect(testWidth(text, Str32Lit("hello "), &style) > hello + 1.0f);
    Expect(testWidth(text, Str32Lit("hello  "), &style) > testWidth(text, Str32Lit("hello "), &style) + 1.0f);
    ExpectEq(testWidth(text, Str32Lit(""), &style), 0);
}
