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
static TextContext* testCreateText(void)
{
    g_TestTextStack = mmStackCreate(g_TestTextMemory, sizeof(g_TestTextMemory));
    TextContext* text = txtCreate(&g_TestTextStack);
    g_TestFontUsed = 0;
    if (!text)
    {
        return 0;
    }
    Str8 robotoBytes = testReadFont("assets/fonts/Roboto-Medium.ttf");
    Str8 neuchaBytes = testReadFont("assets/fonts/Neucha-Regular.ttf");
    g_TestRoboto = testAddFont(text, robotoBytes);
    g_TestNeucha = testAddFont(text, neuchaBytes);
    if (!g_TestRoboto || !g_TestNeucha)
    {
        return 0;
    }
    return text;
}

static TextStyle testMakeTextStyle(void)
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

static TextBox testMakeTextBox(f32 width, f32 height)
{
    TextBox box =
    {
        .x = 100.0f,
        .y = 50.0f,
        .w = width,
        .h = height,
    };
    return box;
}

static DrawRect testMakeTextClip(void)
{
    DrawRect clip =
    {
        .x1 = 4000,
        .y1 = 4000,
    };
    return clip;
}

static Vector2 testMeasure(TextContext* text, Str8 string, const TextStyle* style, f32 width)
{
    DrawRect clip = testMakeTextClip();
    TextBox box = testMakeTextBox(width, 0.0f);
    return txtDraw(text, 0, clip, string, style, box);
}

// NOTE: Draws into g_TestTextList and returns how many glyph quads it pushed.
static u32 testDraw(TextContext* text, Str8 string, const TextStyle* style, TextBox box)
{
    DrawRect clip = testMakeTextClip();
    rListReset(&g_TestTextList, clip);
    txtDraw(text, &g_TestTextList, clip, string, style, box);
    return g_TestTextList.vertexCount / 4;
}

static DrawVertex* testGetQuad(u32 index)
{
    // NOTE: Vertices 0..3 of a quad: top-left, top-right, bottom-right, bottom-left.
    return &g_TestTextList.vertices[index * 4];
}

static b32 testIsNear(f32 a, f32 b)
{
    return fAbs(a - b) < 0.01f;
}

static uptr testParseTag(Str8 string, TextTag* tag)
{
    TextTag empty = {0};
    *tag = empty;
    return txtParseTag(string, 0, tag);
}

Test(TextParseTag)
{
    TextTag tag;
    ExpectEq(testParseTag(Str8Lit("<size=20>x"), &tag), 9);
    ExpectEq(tag.type, TextTagType_Size);
    Expect(tag.size == 20.0f);
    ExpectEq(testParseTag(Str8Lit("<color=#ff8040>"), &tag), 15);
    ExpectEq(tag.type, TextTagType_Color);
    ExpectEq(tag.color, DrawColor(0xff, 0x80, 0x40, 0xff));
    ExpectEq(testParseTag(Str8Lit("<color=#FF804080>"), &tag), 17);
    ExpectEq(tag.color, DrawColor(0xff, 0x80, 0x40, 0x80));
    ExpectEq(testParseTag(Str8Lit("</size>"), &tag), 7);
    ExpectEq(tag.type, TextTagType_EndSize);
    ExpectEq(testParseTag(Str8Lit("</color>"), &tag), 8);
    ExpectEq(tag.type, TextTagType_EndColor);

    // NOTE: Not tags: these are drawn as text.
    ExpectEq(testParseTag(Str8Lit("<size=abc>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<size=0>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<size=401>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<size=>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<color=#ff80>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<color=#gg8040>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<bold>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<size=20"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<size=2<size=20>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("a < b"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("</>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("< size=20>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<SIZE=20>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<size=20 >"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<size=-5>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<size=1000>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<color=ff8040>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("<color=#ff80401>"), &tag), 0);
    ExpectEq(testParseTag(Str8Lit("</size"), &tag), 0);

    // NOTE: The limits are in; the tag ends at the first '>'.
    ExpectEq(testParseTag(Str8Lit("<size=1>"), &tag), 8);
    Expect(tag.size == 1.0f);
    ExpectEq(testParseTag(Str8Lit("<size=400>>"), &tag), 10);
    Expect(tag.size == 400.0f);
    ExpectEq(testParseTag(Str8Lit("<size=007>"), &tag), 10);
    Expect(tag.size == 7.0f);
}

// NOTE: Draws with markup and returns the quad count, the glyphs that survived the tags.
static u32 testDrawMarkup(TextContext* text, Str8 string)
{
    TextStyle style = testMakeTextStyle();
    style.hasMarkup = 1;
    TextBox box = testMakeTextBox(2000.0f, 100.0f);
    return testDraw(text, string, &style, box);
}

Test(TextMarkupNesting)
{
    TextContext* text = testCreateText();
    Require(text);
    u32 red = DrawColor(255, 0, 0, 255);
    u32 blue = DrawColor(0, 0, 255, 255);
    u32 white = testMakeTextStyle().color;

    // NOTE: Nested colors pop back one level at a time.
    Require(testDrawMarkup(text, Str8Lit("<color=#ff0000>a<color=#0000ff>b</color>c</color>d")) == 4);
    ExpectEq(testGetQuad(0)->color, red);
    ExpectEq(testGetQuad(1)->color, blue);
    ExpectEq(testGetQuad(2)->color, red);
    ExpectEq(testGetQuad(3)->color, white);

    // NOTE: Size and color stacks are separate: closing a color doesn't touch the size.
    Require(testDrawMarkup(text, Str8Lit("<size=40><color=#ff0000>x</color>x</size>x")) == 3);
    f32 bigHeight = testGetQuad(0)[3].position.y - testGetQuad(0)[0].position.y;
    Expect(testIsNear(testGetQuad(1)[3].position.y - testGetQuad(1)[0].position.y, bigHeight));
    ExpectEq(testGetQuad(1)->color, white);
    Expect(testGetQuad(2)[3].position.y - testGetQuad(2)[0].position.y < bigHeight);

    // NOTE: An unclosed tag lasts to the end; a bad tag is text and changes nothing.
    Require(testDrawMarkup(text, Str8Lit("<color=#ff0000>ab")) == 2);
    ExpectEq(testGetQuad(1)->color, red);
    ExpectEq(testDrawMarkup(text, Str8Lit("<color=#red>a")), 13);
    ExpectEq(testGetQuad(12)->color, white);

    // NOTE: 16 levels nest; the 17th is drawn as text.
    Str8 tag = Str8Lit("<size=9>");
    u8 nestedTags[512];
    Str8 string =
    {
        .data = nestedTags,
    };
    for (u32 i = 0; i < 17; i += 1)
    {
        memcpy(nestedTags + string.size, tag.data, tag.size);
        string.size += tag.size;
    }
    nestedTags[string.size] = 'x';
    string.size += 1;
    ExpectEq(testDrawMarkup(text, string), 9);
}

Test(TextMarkup)
{
    TextContext* text = testCreateText();
    Require(text);
    TextStyle style = testMakeTextStyle();
    style.hasMarkup = 1;
    TextBox box = testMakeTextBox(1000.0f, 100.0f);

    // NOTE: The tags draw nothing; the sized letter is twice as tall, the colored one red, and the style comes back.
    Require(testDraw(text, Str8Lit("x<size=40><color=#ff0000>x</color></size>x"), &style, box) == 3);
    f32 smallHeight = testGetQuad(0)[3].position.y - testGetQuad(0)[0].position.y;
    f32 bigHeight = testGetQuad(1)[3].position.y - testGetQuad(1)[0].position.y;
    Expect(testIsNear(bigHeight, 2.0f * smallHeight));
    ExpectEq(testGetQuad(0)->color, style.color);
    ExpectEq(testGetQuad(1)->color, DrawColor(255, 0, 0, 255));
    ExpectEq(testGetQuad(2)->color, style.color);
    Expect(testIsNear(testGetQuad(2)[3].position.y - testGetQuad(2)[0].position.y, smallHeight));

    // NOTE: The sizes share a baseline: the bottoms of the two x's line up.
    Expect(fAbs(testGetQuad(0)[3].position.y - testGetQuad(1)[3].position.y) < 2.0f * TEXT_SDF_PADDING * 40.0f / TEXT_BAKE_SIZE);

    // NOTE: A closing tag with nothing open, and markup turned off, are text.
    ExpectEq(testDraw(text, Str8Lit("</size>x"), &style, box), 8);
    style.hasMarkup = 0;
    ExpectEq(testDraw(text, Str8Lit("<size=40>x"), &style, box), 10);
}

Test(TextNonAscii)
{
    TextContext* text = testCreateText();
    Require(text);
    TextStyle style = testMakeTextStyle();
    TextBox box = testMakeTextBox(1000.0f, 100.0f);
    // NOTE: One glyph per character, whatever its size in bytes.
    ExpectEq(testDraw(text, Str8Lit("a\u00E9\u20AC"), &style, box), 3);
    style.hasMarkup = 1;
    ExpectEq(testDraw(text, Str8Lit("\u00E9<size=40>\u20AC</size>\u00E9"), &style, box), 3);
}

Test(TextGlyphCache)
{
    TextContext* text = testCreateText();
    Require(text);
    TextStyle style = testMakeTextStyle();
    txtBeginFrame(text);
    testMeasure(text, Str8Lit("abcabc"), &style, 1000.0f);
    ExpectEq(text->cacheCount, 3);
    ExpectEq(txtEndFrame(text), 0);

    // NOTE: Only a new glyph is uploaded, and only its pixels.
    g_TestUploadCount = 0;
    txtBeginFrame(text);
    testMeasure(text, Str8Lit("abc"), &style, 1000.0f);
    ExpectEq(txtEndFrame(text), 0);
    ExpectEq(g_TestUploadCount, 0);
    txtBeginFrame(text);
    testMeasure(text, Str8Lit("d"), &style, 1000.0f);
    ExpectEq(txtEndFrame(text), 0);
    ExpectEq(g_TestUploadCount, 1);
    const TextGlyph* glyph = txtGetGlyph(text, g_TestRoboto, 'd');
    Require(glyph);
    ExpectEq(g_TestUploadRect.x0, glyph->atlasX);
    ExpectEq(g_TestUploadRect.y0, glyph->atlasY);
    ExpectEq(g_TestUploadRect.x1, glyph->atlasX + glyph->width);
    ExpectEq(g_TestUploadRect.y1, glyph->atlasY + glyph->height);
}

#define TEST_ATLAS_WIDTH 512
#define TEST_ATLAS_HEIGHT 64
#define TEST_MAX_ATLAS_HEIGHT 512

// NOTE: testCreateText with a small atlas, so a few hundred glyphs walk through every size.
static TextContext* testCreateTextWithSmallAtlas(void)
{
    TextContext* text = testCreateText();
    if (!text)
    {
        return 0;
    }
    rDestroyTexture(text->atlas.texture);
    b32 isCreated = atlCreate(&text->atlas, "font atlas", TEST_ATLAS_WIDTH, TEST_ATLAS_HEIGHT, TEST_MAX_ATLAS_HEIGHT);
    return isCreated ? text : 0;
}

// NOTE: Bakes Roboto's glyphs from firstCodepoint on until one doesn't fit, and returns that one's codepoint.
static u32 testFillAtlas(TextContext* text, u32 firstCodepoint)
{
    u32 codepoint = firstCodepoint;
    const TextGlyph* glyph = txtGetGlyph(text, g_TestRoboto, codepoint);
    while (glyph)
    {
        codepoint += 1;
        glyph = txtGetGlyph(text, g_TestRoboto, codepoint);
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
    const u8* atlasPixels = g_TestTextureStore.slots[text->atlas.texture].atlasPixels;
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
        int width = 0;
        int height = 0;
        u8* sdf = stbtt_GetGlyphSDF(&g_TestRoboto->info, g_TestRoboto->bakeScale, glyph->index, TEXT_SDF_PADDING,
                                    TEXT_SDF_ON_EDGE, distanceScale, &width, &height, 0, 0);
        ExpectEq(glyph->width, width);
        ExpectEq(glyph->height, height);
        // NOTE: One pixel more than the glyph: the gap is its own too.
        Require(glyph->atlasX + width < text->atlas.width && glyph->atlasY + height < text->atlas.height);
        for (i32 y = 0; sdf && y <= height; y += 1)
        {
            const u8* row = atlasPixels + (glyph->atlasY + y) * text->atlas.width + glyph->atlasX;
            for (i32 x = 0; x <= width; x += 1)
            {
                b32 isGap = x == width || y == height;
                u8 expected = isGap ? 0 : sdf[y * width + x];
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
    TextContext* text = testCreateTextWithSmallAtlas();
    Require(text);
    TextStyle style = testMakeTextStyle();
    TextBox box = testMakeTextBox(1000.0f, 100.0f);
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
        u32 texture = text->atlas.texture;
        i32 oldHeight = text->atlas.height;
        u32 oldCount = text->cacheCount;
        ExpectEq(txtEndFrame(text), 1);
        ExpectEq(text->atlas.height, oldHeight);

        txtBeginFrame(text);
        TextCacheInfo info = txtGetCacheInfo(text);
        ExpectEq(info.atlasWidth, TEST_ATLAS_WIDTH);
        ExpectEq(info.atlasHeight, heights[i]);
        ExpectEq(info.glyphCount, oldCount);
        Expect(!info.isClosed);
        ExpectEq(text->atlas.texture, texture);
        ExpectEq(rGetTexture(texture)->height, heights[i]);

        // NOTE: The glyph from before the step keeps its entry; its UVs use the new size.
        Expect(txtGetGlyph(text, g_TestRoboto, '!') == first);
        Expect(memcmp(first, &firstBefore, sizeof(TextGlyph)) == 0);
        Require(testDraw(text, Str8Lit("!"), &style, box) == 1);
        Expect(testGetQuad(0)[2].uv.x == (f32)(first->atlasX + first->width) / (f32)TEST_ATLAS_WIDTH);
        Expect(testGetQuad(0)[2].uv.y == (f32)(first->atlasY + first->height) / (f32)heights[i]);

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
static void testExpectClosedCache(TextContext* text, Str8 newGlyph)
{
    TextStyle style = testMakeTextStyle();
    TextBox box = testMakeTextBox(1000.0f, 100.0f);
    Expect(txtGetCacheInfo(text).isClosed);
    u32 glyphCount = text->cacheCount;
    u32 texture = text->atlas.texture;
    MemoryScopeHooks oldHooks = g_MemoryScopeHooks;
    g_MemoryScopeHooks.onMark = testCountBakes;
    g_TestBakeCount = 0;
    for (u32 frame = 0; frame < 2; frame += 1)
    {
        txtBeginFrame(text);
        ExpectEq(testDraw(text, Str8Lit("!"), &style, box), 1);
        ExpectEq(testDraw(text, newGlyph, &style, box), 0);
        ExpectEq(txtEndFrame(text), 0);
    }
    g_MemoryScopeHooks = oldHooks;
    ExpectEq(g_TestBakeCount, 0);
    ExpectEq(text->cacheCount, glyphCount);
    ExpectEq(text->atlas.texture, texture);
}

Test(TextFullAtlasClosesCache)
{
    TextContext* text = testCreateTextWithSmallAtlas();
    Require(text);
    u32 skippedCodepoint = testFillLargestAtlas(text);
    u8 glyphText[UTF8_MAX_BYTES];
    u32 glyphTextSize = utf8Encode(skippedCodepoint, glyphText);
    ExpectEq(text->atlas.height, TEST_MAX_ATLAS_HEIGHT);
    Str8 newGlyph =
    {
        .data = glyphText,
        .size = glyphTextSize,
    };
    testExpectClosedCache(text, newGlyph);
    testExpectGlyphsInAtlas(text);
}

Test(TextFullTableClosesCache)
{
    TextContext* text = testCreateText();
    Require(text);
    Require(txtGetGlyph(text, g_TestRoboto, '!'));
    text->cacheCount = TEXT_CACHE_LIMIT;
    txtBeginFrame(text);
    Expect(!txtGetGlyph(text, g_TestRoboto, 'd'));
    ExpectEq(txtEndFrame(text), 0);
    ExpectEq(text->atlas.height, TEXT_ATLAS_HEIGHT);
    testExpectClosedCache(text, Str8Lit("d"));
}

Test(TextFailedGrowthClosesCache)
{
    TextContext* text = testCreateTextWithSmallAtlas();
    Require(text);
    txtBeginFrame(text);
    u32 skippedCodepoint = testFillAtlas(text, '!');
    u8 glyphText[UTF8_MAX_BYTES];
    u32 glyphTextSize = utf8Encode(skippedCodepoint, glyphText);
    ExpectEq(txtEndFrame(text), 1);

    Str8 newGlyph =
    {
        .data = glyphText,
        .size = glyphTextSize,
    };
    g_TestShouldFailPageCommit = 1;
    txtBeginFrame(text);
    g_TestShouldFailPageCommit = 0;
    ExpectEq(txtEndFrame(text), 0);
    ExpectEq(text->atlas.height, TEST_ATLAS_HEIGHT);
    testExpectClosedCache(text, newGlyph);
}

Test(TextPrewarm)
{
    TextContext* text = testCreateText();
    Require(text);
    txtPrewarm(text, g_TestRoboto, ' ', '~');
    ExpectEq(text->cacheCount, 95);

    // NOTE: Drawing prewarmed characters bakes nothing new.
    TextStyle style = testMakeTextStyle();
    txtBeginFrame(text);
    testMeasure(text, Str8Lit("Hello, world! {123} ~"), &style, 1000.0f);
    ExpectEq(text->cacheCount, 95);
    ExpectEq(txtEndFrame(text), 0);
}

Test(TextFonts)
{
    TextContext* text = testCreateText();
    Require(text);
    TextStyle style = testMakeTextStyle();
    f32 robotoWidth = testMeasure(text, Str8Lit("hello"), &style, 1000.0f).x;
    style.font = g_TestNeucha;
    f32 neuchaWidth = testMeasure(text, Str8Lit("hello"), &style, 1000.0f).x;
    Expect(robotoWidth != neuchaWidth);

    // NOTE: The same codepoint in two fonts is two glyphs.
    ExpectEq(text->cacheCount, 8);
    const TextGlyph* robotoGlyph = txtGetGlyph(text, g_TestRoboto, 'h');
    const TextGlyph* neuchaGlyph = txtGetGlyph(text, g_TestNeucha, 'h');
    Require(robotoGlyph && neuchaGlyph);
    Expect(robotoGlyph != neuchaGlyph);
    ExpectEq(text->cacheCount, 8);

    // NOTE: A codepoint the font lacks draws its missing glyph, index 0, which still takes space.
    const TextGlyph* missingGlyph = txtGetGlyph(text, g_TestRoboto, 0x4F60);
    Require(missingGlyph);
    ExpectEq(missingGlyph->index, 0);
    Expect(missingGlyph->advance > 0.0f);

    // NOTE: No font draws nothing.
    style.font = 0;
    Expect(testMeasure(text, Str8Lit("hello"), &style, 1000.0f).x == 0.0f);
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
    TextContext* text = testCreateText();
    Require(text);
    Expect(testExpectKerningMatches(g_TestRoboto) > 0);
    Expect(testExpectKerningMatches(g_TestNeucha) > 0);

    // NOTE: The layout applies it, with the pair the right way round: "LT" kerns differently from "TL".
    TextStyle style = testMakeTextStyle();
    const TextGlyph* glyphL = txtGetGlyph(text, g_TestRoboto, 'L');
    const TextGlyph* glyphT = txtGetGlyph(text, g_TestRoboto, 'T');
    Require(glyphL && glyphT);
    i32 units = stbtt_GetGlyphKernAdvance(&g_TestRoboto->info, glyphL->index, glyphT->index);
    Expect(units != stbtt_GetGlyphKernAdvance(&g_TestRoboto->info, glyphT->index, glyphL->index));
    f32 bakedWidth = glyphL->advance + glyphT->advance + (f32)units * g_TestRoboto->bakeScale;
    Expect(testIsNear(txtMeasureWidth(text, Str8Lit("LT"), &style), bakedWidth * style.size / TEXT_BAKE_SIZE));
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
    TextStyle style = testMakeTextStyle();
    style.font = font;
    ExpectEq(testDraw(text, Str8Lit("LT"), &style, testMakeTextBox(1000.0f, 100.0f)), 2);
    f32 advanceWidth = txtMeasureWidth(text, Str8Lit("L"), &style) + txtMeasureWidth(text, Str8Lit("T"), &style);
    Expect(testIsNear(txtMeasureWidth(text, Str8Lit("LT"), &style), advanceWidth));
}

Test(TextKerningGlyphLimit)
{
    TextContext* text = testCreateText();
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
    TextContext* text = testCreateText();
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
    TextContext* text = testCreateText();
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
    TextContext* text = testCreateText();
    Require(text);
    TextStyle style = testMakeTextStyle();
    Vector2 oneLineSize = testMeasure(text, Str8Lit("hello world"), &style, 1000.0f);
    Expect(oneLineSize.x > 0.0f && oneLineSize.y > 0.0f);
    ExpectEq(testMeasure(text, Str8Lit(""), &style, 1000.0f).y, 0);

    // NOTE: '\n' breaks; an empty line between keeps its height. Without wrap a narrow box changes nothing.
    Expect(testIsNear(testMeasure(text, Str8Lit("hello\nworld"), &style, 1000.0f).y, 2.0f * oneLineSize.y));
    Expect(testIsNear(testMeasure(text, Str8Lit("hello\n\nworld"), &style, 1000.0f).y, 3.0f * oneLineSize.y));
    Expect(testIsNear(testMeasure(text, Str8Lit("hello world"), &style, 10.0f).y, oneLineSize.y));

    // NOTE: Wrapping breaks at the space and drops it; a word wider than the box breaks between characters.
    style.shouldWrap = 1;
    Vector2 helloSize = testMeasure(text, Str8Lit("hello"), &style, 1000.0f);
    Vector2 worldSize = testMeasure(text, Str8Lit("world"), &style, 1000.0f);
    f32 widestWidth = fMax(helloSize.x, worldSize.x);
    Vector2 wrappedSize = testMeasure(text, Str8Lit("hello world"), &style, widestWidth + 1.0f);
    Expect(testIsNear(wrappedSize.y, 2.0f * oneLineSize.y));
    Expect(testIsNear(wrappedSize.x, widestWidth));
    Vector2 splitSize = testMeasure(text, Str8Lit("hello"), &style, 0.5f * helloSize.x);
    Expect(splitSize.y >= 2.0f * oneLineSize.y - 0.01f);
    Expect(splitSize.x <= 0.5f * helloSize.x);

    // NOTE: Line height scales every line; letter spacing adds between characters, not after the last.
    style.shouldWrap = 0;
    style.lineHeight = 2.0f;
    Expect(testIsNear(testMeasure(text, Str8Lit("hello\nworld"), &style, 1000.0f).y, 4.0f * oneLineSize.y));
    style.lineHeight = 0.0f;
    style.letterSpacing = 3.0f;
    Expect(testIsNear(testMeasure(text, Str8Lit("hello"), &style, 1000.0f).x, helloSize.x + 4.0f * 3.0f));

    // NOTE: Scale multiplies everything: size, letter spacing, line height.
    style.scale = 2.0f;
    Vector2 scaledSize = testMeasure(text, Str8Lit("hello"), &style, 1000.0f);
    Expect(testIsNear(scaledSize.x, 2.0f * (helloSize.x + 4.0f * 3.0f)));
    Expect(testIsNear(scaledSize.y, 2.0f * oneLineSize.y));
}

Test(TextAlign)
{
    TextContext* text = testCreateText();
    Require(text);
    TextStyle style = testMakeTextStyle();
    TextBox box = testMakeTextBox(400.0f, 300.0f);
    f32 width = testMeasure(text, Str8Lit("hello"), &style, 1000.0f).x;
    f32 height = testMeasure(text, Str8Lit("hello"), &style, 1000.0f).y;

    Require(testDraw(text, Str8Lit("hello"), &style, box) == 5);
    f32 left = testGetQuad(0)->position.x;
    f32 top = testGetQuad(0)->position.y;
    style.align = TextAlign_Center;
    style.valign = TextVAlign_Center;
    testDraw(text, Str8Lit("hello"), &style, box);
    Expect(testIsNear(testGetQuad(0)->position.x - left, 0.5f * (box.w - width)));
    // NOTE: The baseline is rounded to a pixel.
    Expect(fAbs(testGetQuad(0)->position.y - top - 0.5f * (box.h - height)) <= 1.0f);
    style.align = TextAlign_Right;
    style.valign = TextVAlign_Bottom;
    testDraw(text, Str8Lit("hello"), &style, box);
    Expect(testIsNear(testGetQuad(0)->position.x - left, box.w - width));
    Expect(fAbs(testGetQuad(0)->position.y - top - (box.h - height)) <= 1.0f);

    // NOTE: Justify stretches a wrapped line to the box width: the last glyph of the first line moves right by the
    // slack. The paragraph's last line stays left-aligned.
    style.shouldWrap = 1;
    style.valign = TextVAlign_Top;
    style.align = TextAlign_Left;
    f32 firstLineWidth = testMeasure(text, Str8Lit("aa bb cc"), &style, 1000.0f).x;
    box.w = firstLineWidth + 0.5f * testMeasure(text, Str8Lit("dd"), &style, 1000.0f).x;
    Require(testDraw(text, Str8Lit("aa bb cc dd"), &style, box) == 8);
    f32 leftCc = testGetQuad(5)->position.x;
    f32 leftBb = testGetQuad(2)->position.x;
    f32 leftDd = testGetQuad(6)->position.x;
    style.align = TextAlign_Justify;
    testDraw(text, Str8Lit("aa bb cc dd"), &style, box);
    f32 slack = box.w - firstLineWidth;
    Expect(testIsNear(testGetQuad(5)->position.x - leftCc, slack));
    Expect(testIsNear(testGetQuad(2)->position.x - leftBb, 0.5f * slack));
    Expect(testIsNear(testGetQuad(6)->position.x, leftDd));
}

Test(TextClip)
{
    TextContext* text = testCreateText();
    Require(text);
    TextStyle style = testMakeTextStyle();
    TextBox box = testMakeTextBox(1000.0f, 0.0f);
    Require(testDraw(text, Str8Lit("aaaaaaaaaa"), &style, box) == 10);
    DrawVertex third = *testGetQuad(2);
    DrawVertex sixth = *testGetQuad(5);

    // NOTE: Between the second letter's right edge and the seventh's left: the four between are drawn, also where the
    // clip cuts them. Neighbor quads overlap by their padding.
    DrawRect clip = testMakeTextClip();
    clip.x0 = (i32)fCeil(testGetQuad(1)[1].position.x);
    clip.x1 = (i32)fFloor(testGetQuad(6)->position.x);
    rListReset(&g_TestTextList, testMakeTextClip());
    Vector2 size = txtDraw(text, &g_TestTextList, clip, Str8Lit("aaaaaaaaaa"), &style, box);
    ExpectEq(g_TestTextList.vertexCount / 4, 4);
    Expect(testIsNear(testGetQuad(0)->position.x, third.position.x));
    Expect(testIsNear(testGetQuad(3)->position.x, sixth.position.x));
    Expect(testIsNear(size.x, testMeasure(text, Str8Lit("aaaaaaaaaa"), &style, 1000.0f).x));

    // NOTE: Three lines, the clip covers only the second.
    f32 lineHeight = testMeasure(text, Str8Lit("a"), &style, 1000.0f).y;
    clip = testMakeTextClip();
    clip.y0 = (i32)(box.y + 1.2f * lineHeight);
    clip.y1 = (i32)(box.y + 1.8f * lineHeight);
    rListReset(&g_TestTextList, testMakeTextClip());
    txtDraw(text, &g_TestTextList, clip, Str8Lit("a\naa\na"), &style, box);
    ExpectEq(g_TestTextList.vertexCount / 4, 2);
}

static f32 testMeasureWidth(TextContext* text, Str8 string, const TextStyle* style)
{
    return txtMeasureWidth(text, string, style);
}

Test(TextWidth)
{
    TextContext* text = testCreateText();
    Require(text);
    TextStyle style = testMakeTextStyle();
    // NOTE: The same width as a layout of the line, but trailing spaces count: a caret after them must move.
    f32 helloWidth = testMeasureWidth(text, Str8Lit("hello"), &style);
    Expect(testIsNear(helloWidth, testMeasure(text, Str8Lit("hello"), &style, 1000.0f).x));
    Expect(testMeasureWidth(text, Str8Lit("hello "), &style) > helloWidth + 1.0f);
    Expect(testMeasureWidth(text, Str8Lit("hello  "), &style) > testMeasureWidth(text, Str8Lit("hello "), &style) + 1.0f);
    ExpectEq(testMeasureWidth(text, Str8Lit(""), &style), 0);
}
