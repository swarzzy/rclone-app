// Text: UTF-8, markup, glyph cache, line breaking and alignment (Text.c). The fonts come from assets/fonts, so the
// runner must start in the repo root (build.bat does).

static u8 g_TestTextMemory[Megabytes(8)];
static u8 g_TestFontBytes[Megabytes(1)];
static uptr g_TestFontUsed;
static DrawList g_TestTextList;
static TextFont* g_TestRoboto;
static TextFont* g_TestNeucha;

static TextFont* testLoadFont(TextContext* text, const char* path)
{
    FILE* file = fopen(path, "rb");
    if (!file)
    {
        return 0;
    }
    u8* data = g_TestFontBytes + g_TestFontUsed;
    uptr size = fread(data, 1, sizeof(g_TestFontBytes) - g_TestFontUsed, file);
    fclose(file);
    g_TestFontUsed += size;
    Str8 bytes =
    {
        .data = data,
        .size = size,
    };
    return txtAddFont(text, bytes);
}

// NOTE: A new context with Roboto and Neucha for every test.
static TextContext* testText(void)
{
    MemoryStack stack = mmStackCreate(g_TestTextMemory, sizeof(g_TestTextMemory));
    TextContext* text = txtCreate(&stack);
    g_TestFontUsed = 0;
    if (!text)
    {
        return 0;
    }
    g_TestRoboto = testLoadFont(text, "assets/fonts/Roboto-Medium.ttf");
    g_TestNeucha = testLoadFont(text, "assets/fonts/Neucha-Regular.ttf");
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
    ExpectEq(text->dirty, 0);

    // NOTE: A full cache skips new glyphs for the frame, asks for another, and starts over empty next frame.
    txtBeginFrame(text);
    text->cacheCount = TEXT_CACHE_LIMIT;
    Vector2 skipped = testMeasure(text, Str32Lit("d"), &style, 1000.0f);
    Expect(skipped.x == 0.0f);
    ExpectEq(txtEndFrame(text), 1);
    txtBeginFrame(text);
    ExpectEq(text->cacheCount, 0);
    Vector2 drawn = testMeasure(text, Str32Lit("d"), &style, 1000.0f);
    Expect(drawn.x > 0.0f);
    ExpectEq(txtEndFrame(text), 0);
}

Test(TextPrewarm)
{
    TextContext* text = testText();
    Require(text);
    txtPrewarm(text, g_TestRoboto, ' ', '~');
    ExpectEq(text->cacheCount, 95);
    Expect(text->dirty);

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
