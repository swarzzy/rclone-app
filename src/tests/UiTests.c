// UI IDs, layout, and the script channel (Ui.c, UiScript.c).

static DrawList g_TestDrawList;
static UiContext g_TestUi;

static SysInput testUiInput(f32 dpiScale)
{
    SysInput input = {0};
    input.windowWidth = 800;
    input.windowHeight = 600;
    input.dpiScale = dpiScale;
    input.mouse = MakeVector2(-1.0f, -1.0f);
    return input;
}

static UiContext* testUiReset(void)
{
    g_TestUi = (UiContext){0};
    return &g_TestUi;
}

Test(UiHashKnownValues)
{
    // NOTE: FNV-1a of "a"; a seed changes it, the same input gives the same id.
    ExpectEq(uiHash(Str8Lit("a"), 0), 0xe40c292c);
    Expect(uiHash(Str8Lit("a"), 1) != uiHash(Str8Lit("a"), 0));
    ExpectEq(uiHash(Str8Lit("Sync"), 7), uiHash(Str8Lit("Sync"), 7));
    Expect(uiHash(Str8Lit("ab"), 0) != uiHash(Str8Lit("ba"), 0));
    Expect(uiHash(Str8Lit(""), 0) != 0);
}

Test(UiIdsDependOnScope)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiButton(ui, Str8Lit("Open"), 0);
    uiPushIndex(ui, 0);
    uiButton(ui, Str8Lit("Open"), 0);
    uiPopId(ui);
    uiPushIndex(ui, 1);
    uiButton(ui, Str8Lit("Open"), 0);
    uiPopId(ui);
    uiEnd(ui);

    Require(ui->last->count == 3);
    UiWidget* w = ui->last->widgets;
    ExpectEq(w[0].id, uiHash(Str8Lit("Open"), 0));
    Expect(w[1].id != w[0].id);
    Expect(w[2].id != w[1].id && w[2].id != w[0].id);
    ExpectEq(w[0].parent, 0);
    Expect(w[1].parent != 0);

    // NOTE: The same calls next frame give the same ids, so hot/active state carries over.
    u32 first = w[1].id;
    uiBegin(ui, &input, &g_TestDrawList);
    uiButton(ui, Str8Lit("Open"), 0);
    uiPushIndex(ui, 0);
    uiButton(ui, Str8Lit("Open"), 0);
    uiPopId(ui);
    uiEnd(ui);
    ExpectEq(ui->last->widgets[1].id, first);
}

Test(UiLayoutColumnAndRow)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiButton(ui, Str8Lit("A"), 100);
    uiBeginRow(ui);
    uiButton(ui, Str8Lit("B"), 100);
    uiButton(ui, Str8Lit("C"), 0);
    uiEndRow(ui);
    f32 value = 0.0f;
    uiSlider(ui, Str8Lit("D"), &value, 0.0f, 1.0f, 0);
    uiEnd(ui);

    Require(ui->last->count == 4);
    UiWidget* w = ui->last->widgets;
    // NOTE: 12 padding, 28 high buttons, 6 spacing; the window is 800 wide, so the content is 776.
    ExpectEq(w[0].rect.x, 12);
    ExpectEq(w[0].rect.y, 12);
    ExpectEq(w[0].rect.w, 100);
    ExpectEq(w[0].rect.h, 28);
    ExpectEq(w[1].rect.x, 12);
    ExpectEq(w[1].rect.y, 46);
    ExpectEq(w[2].rect.x, 118);
    ExpectEq(w[2].rect.y, 46);
    ExpectEq(w[2].rect.w, 776 - 106);
    ExpectEq(w[3].rect.y, 80);
    ExpectEq(w[3].rect.w, 776);
    ExpectEq(w[3].rect.h, 20);
}

Test(UiLayoutEmptyRowTakesNoSpace)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginRow(ui);
    uiEndRow(ui);
    uiButton(ui, Str8Lit("A"), 100);
    uiEnd(ui);
    ExpectEq(ui->last->widgets[0].rect.y, 12);
}

Test(UiLayoutScalesWithDpi)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(2.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiButton(ui, Str8Lit("A"), 100);
    uiButton(ui, Str8Lit("B"), 100);
    uiEnd(ui);

    UiWidget* w = ui->last->widgets;
    ExpectEq(w[0].rect.x, 24);
    ExpectEq(w[0].rect.w, 200);
    ExpectEq(w[0].rect.h, 56);
    ExpectEq(w[1].rect.y, 24 + 56 + 12);
}

static void testUiScrollFrame(UiContext* ui, SysInput* input, UiScroll* scroll)
{
    uiBegin(ui, input, &g_TestDrawList);
    uiBeginScroll(ui, Str8Lit("List"), scroll, 200, 100);
    for (u32 i = 0; i < 5; i += 1)
    {
        uiPushIndex(ui, i);
        uiButton(ui, Str8Lit("Row"), 0);
        uiPopId(ui);
    }
    uiEndScroll(ui);
    uiEnd(ui);
}

Test(UiLayoutHeightZeroFillsWindow)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiScroll scroll = {0};
    uiBegin(ui, &input, &g_TestDrawList);
    uiButton(ui, Str8Lit("A"), 100);
    uiBeginScroll(ui, Str8Lit("V"), &scroll, 0, 0);
    uiEndScroll(ui);
    uiEnd(ui);

    // NOTE: Starts below A (12 + 28 + 6) and ends at the bottom padding: 600 - 12 - 46.
    UiWidget* w = ui->last->widgets;
    ExpectEq(w[1].type, UiWidgetType_Scroll);
    ExpectEq(w[1].rect.y, 46);
    ExpectEq(w[1].rect.h, 542);
    ExpectEq(w[1].rect.w, 776);
}

Test(UiLayoutRowTakesTallestHeight)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    f32 value = 0.0f;
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginRow(ui);
    uiSlider(ui, Str8Lit("S"), &value, 0.0f, 1.0f, 200);
    uiButton(ui, Str8Lit("B"), 100);
    uiEndRow(ui);
    uiButton(ui, Str8Lit("C"), 100);
    uiEnd(ui);

    UiWidget* w = ui->last->widgets;
    ExpectEq(w[0].rect.y, 12);
    ExpectEq(w[0].rect.h, 20);
    ExpectEq(w[1].rect.x, 12 + 200 + 6);
    // NOTE: The row is 28 high (the button), not 20 (the slider, which came first).
    ExpectEq(w[2].rect.y, 12 + 28 + 6);
}

Test(UiLayoutRowOverflowGivesZeroWidth)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginRow(ui);
    uiButton(ui, Str8Lit("A"), 900);
    uiButton(ui, Str8Lit("B"), 0);
    uiEndRow(ui);
    uiEnd(ui);

    UiWidget* w = ui->last->widgets;
    ExpectEq(w[0].rect.w, 900);
    ExpectEq(w[1].rect.w, 0);
}

Test(UiLayoutFractionalDpiFloors)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.75f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiButton(ui, Str8Lit("A"), 100);
    uiBeginRow(ui);
    uiButton(ui, Str8Lit("B"), 100);
    uiButton(ui, Str8Lit("C"), 100);
    uiEndRow(ui);
    uiEnd(ui);

    // NOTE: Padding 21, size 175 x 49, spacing 10.5: positions land on halves and round down.
    UiWidget* w = ui->last->widgets;
    ExpectEq(w[0].rect.x, 21);
    ExpectEq(w[0].rect.w, 175);
    ExpectEq(w[0].rect.h, 49);
    ExpectEq(w[1].rect.y, 80);
    ExpectEq(w[2].rect.x, 206);
}

Test(UiLayoutRowInScrollview)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiScroll scroll = {0};
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginScroll(ui, Str8Lit("V"), &scroll, 300, 200);
    uiBeginRow(ui);
    uiButton(ui, Str8Lit("A"), 100);
    uiButton(ui, Str8Lit("B"), 0);
    uiEndRow(ui);
    uiButton(ui, Str8Lit("C"), 0);
    uiEndScroll(ui);
    uiEnd(ui);

    // NOTE: The view's content is 290 wide (300 minus a 10 scrollbar), padded by 6: x 18, width 278.
    Require(ui->last->count == 5);
    UiWidget* w = ui->last->widgets;
    ExpectEq(w[2].rect.x, 18);
    ExpectEq(w[2].rect.y, 18);
    ExpectEq(w[3].rect.x, 18 + 100 + 6);
    ExpectEq(w[3].rect.w, 278 - 106);
    ExpectEq(w[4].rect.y, 18 + 28 + 6);
    ExpectEq(w[4].rect.w, 278);
}

Test(UiScrollClipsAndMeasures)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiScroll scroll = {0};
    testUiScrollFrame(ui, &input, &scroll);
    // NOTE: 6 padding, five 28 rows with 6 between, 6 padding.
    Expect(scroll.contentHeight == 6.0f + 5.0f * 28.0f + 4.0f * 6.0f + 6.0f);
    UiWidget* w = ui->last->widgets;
    Require(ui->last->count == 7);
    ExpectEq(w[0].type, UiWidgetType_Scroll);
    ExpectEq(w[1].type, UiWidgetType_Scrollbar);
    ExpectEq(w[2].rect.y, 12 + 6);
    // NOTE: The fourth row starts at 18 + 3 * 34 = 120, below the 112 bottom of the view.
    ExpectEq(w[5].flags & UiWidgetFlag_Hidden, UiWidgetFlag_Hidden);
    ExpectEq(w[4].flags & UiWidgetFlag_Hidden, 0);

    // NOTE: The wheel goes to the scrollview the mouse was over last frame, and stops at the end of the content.
    input.mouse = MakeVector2(50.0f, 50.0f);
    testUiScrollFrame(ui, &input, &scroll);
    input.wheel = -10.0f;
    testUiScrollFrame(ui, &input, &scroll);
    Expect(scroll.offset == scroll.contentHeight - 100.0f);
    ExpectEq(ui->last->widgets[2].rect.y, 12 + 6 - (i32)scroll.offset);
}

Test(UiButtonClickInOneUpdate)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    input.mouse = MakeVector2(20.0f, 20.0f);
    inpButton(&input.mouseButtons[MouseButton_Left], 1);
    inpButton(&input.mouseButtons[MouseButton_Left], 0);
    uiBegin(ui, &input, &g_TestDrawList);
    b32 clicked = uiButton(ui, Str8Lit("A"), 100);
    uiEnd(ui);
    Expect(clicked);
    ExpectEq(ui->active, 0);

    // NOTE: Pressing on the button and releasing off it is not a click.
    inpEndUpdate(&input);
    inpButton(&input.mouseButtons[MouseButton_Left], 1);
    uiBegin(ui, &input, &g_TestDrawList);
    Expect(!uiButton(ui, Str8Lit("A"), 100));
    uiEnd(ui);
    ExpectEq(ui->active, ui->last->widgets[0].id);
    inpEndUpdate(&input);
    input.mouse = MakeVector2(500.0f, 500.0f);
    inpButton(&input.mouseButtons[MouseButton_Left], 0);
    uiBegin(ui, &input, &g_TestDrawList);
    Expect(!uiButton(ui, Str8Lit("A"), 100));
    uiEnd(ui);
    ExpectEq(ui->active, 0);
}

Test(UiScriptParse)
{
    static UiScript script;
    u32 errorLine = 0;
    Str8 good = Str8Lit("# comment\n\nclick \"Add folder\"\r\ndrag Bandwidth 30 -2.5\nscroll #0000abcd -3\nkey escape\nframes 4\ndump\nquit\n");
    Require(uiScriptParse(&script, good, &errorLine));
    ExpectEq(script.commandCount, 7);
    ExpectEq(script.commands[0].type, UiCommandType_Click);
    Expect(script.commands[0].target.size == 10 && memcmp(script.commands[0].target.data, "Add folder", 10) == 0);
    ExpectEq(script.commands[0].line, 3);
    Expect(script.commands[1].x == 30.0f && script.commands[1].y == -2.5f);
    ExpectEq(script.commands[2].targetId, 0xabcd);
    Expect(script.commands[2].x == -3.0f);
    ExpectEq(script.commands[3].key, Key_Escape);
    ExpectEq(script.commands[4].count, 4);
    ExpectEq(script.commands[6].type, UiCommandType_Quit);

    Expect(!uiScriptParse(&script, Str8Lit("click A\njump B\n"), &errorLine));
    ExpectEq(errorLine, 2);
    Expect(!uiScriptParse(&script, Str8Lit("drag A 1\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("frames x\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("key f13\n"), &errorLine));
}

static b32 testContains(Str8 text, const char* part)
{
    uptr partSize = strlen(part);
    for (uptr i = 0; i + partSize <= text.size; i += 1)
    {
        if (memcmp(text.data + i, part, partSize) == 0)
        {
            return 1;
        }
    }
    return 0;
}

typedef struct TestScriptScreen
{
    u32 clicks;
    u32 escapes;
    f32 value;
    UiScroll scroll;
} TestScriptScreen;

// NOTE: One update the way App.c runs it: the script edits a copy of the input, then the screen is built.
static b32 testScriptUpdate(UiContext* ui, UiScript* script, SysInput* input, TestScriptScreen* screen)
{
    SysInput frameInput = *input;
    b32 running = uiScriptStep(script, ui, &frameInput);
    uiBegin(ui, &frameInput, &g_TestDrawList);
    if (uiButton(ui, Str8Lit("A"), 100))
    {
        screen->clicks += 1;
    }
    uiSlider(ui, Str8Lit("S"), &screen->value, 0.0f, 100.0f, 200);
    uiBeginScroll(ui, Str8Lit("V"), &screen->scroll, 200, 100);
    for (u32 i = 0; i < 5; i += 1)
    {
        uiPushIndex(ui, i);
        uiButton(ui, Str8Lit("Row"), 0);
        uiPopId(ui);
    }
    uiEndScroll(ui);
    uiEnd(ui);
    if (frameInput.keys[Key_Escape].pressCount > 0)
    {
        screen->escapes += 1;
    }
    return running;
}

static u8 g_TestScriptMemory[Megabytes(2)];

Test(UiScriptDrivesWidgets)
{
    UiContext* ui = testUiReset();
    MemoryStack stack = mmStackCreate(g_TestScriptMemory, sizeof(g_TestScriptMemory));
    Str8 text = Str8Lit("click A\ndrag S 50 0\nscroll V -2\nkey escape\nframes 3\ndump\nclick Missing\nquit\nframes 5\n");
    UiScript* script = uiScriptCreate(&stack, text);
    Require(script);
    SysInput input = testUiInput(1.0f);
    TestScriptScreen screen = {0};
    screen.value = 50.0f;

    // NOTE: 1 update to build a first frame to aim at, click 3, drag 1 + 1 + 8 + 1, scroll 2, key 1, frames 3. Then
    // dump, the failed click and quit need no update of their own; they run in one more, and the frames after quit
    // never run.
    u32 updates = 0;
    while (testScriptUpdate(ui, script, &input, &screen) && updates < 100)
    {
        updates += 1;
    }
    ExpectEq(updates, 22);
    ExpectEq(screen.clicks, 1);
    ExpectEq(screen.escapes, 1);
    // NOTE: The press lands on the handle at 50, then the mouse moves 50 px right along the track.
    Expect(screen.value > 60.0f && screen.value < 100.0f);
    Expect(screen.scroll.offset > 0.0f);
    Expect(uiScriptQuit(script));

    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "frame "));
    char line[128];
    stbsp_snprintf(line, sizeof(line), "%08x 00000000 button \"A\" 12 12 100 28 - 0\n", uiHash(Str8Lit("A"), 0));
    Expect(testContains(dump, line));
    Expect(testContains(dump, "error line 7: no visible widget \"Missing\""));
    ExpectEq(uiScriptTakeDump(script).size, 0);
}

Test(UiScriptBadLineQuits)
{
    UiContext* ui = testUiReset();
    MemoryStack stack = mmStackCreate(g_TestScriptMemory, sizeof(g_TestScriptMemory));
    UiScript* script = uiScriptCreate(&stack, Str8Lit("click A\njump B\n"));
    Require(script);
    SysInput input = testUiInput(1.0f);
    TestScriptScreen screen = {0};
    Expect(!testScriptUpdate(ui, script, &input, &screen));
    ExpectEq(screen.clicks, 0);
    Expect(uiScriptQuit(script));
    Str8 dump = uiScriptTakeDump(script);
    Expect(dump.size == 26 && memcmp(dump.data, "error line 2: bad command\n", 26) == 0);
}

Test(UiTextAndLabels)
{
    TextContext* text = testText();
    Require(text);
    UiContext* ui = testUiReset();
    ui->text = text;
    ui->font = g_TestRoboto;
    SysInput input = testUiInput(1.0f);
    TextStyle style =
    {
        .font = g_TestRoboto,
        .size = 20.0f,
        .color = DrawColor(255, 255, 255, 255),
        .wrap = 1,
        .scale = 1.0f,
    };
    f32 oneLine = testMeasure(text, "hello", &style, 1000.0f).y;
    f32 helloWidth = testMeasure(text, "hello", &style, 1000.0f).x;

    // NOTE: Height 0 fits the text: two lines when the width wraps it. The record's value is the text's width.
    uiBegin(ui, &input, &g_TestDrawList);
    uiText(ui, Str8Lit("hello hello"), &style, helloWidth + 10.0f, 0);
    uiButton(ui, Str8Lit("Open"), 60);
    uiEnd(ui);
    Require(ui->last->count == 2);
    UiWidget* block = &ui->last->widgets[0];
    ExpectEq(block->type, UiWidgetType_Text);
    ExpectEq(block->rect.h, fCeil(2.0f * oneLine));
    Expect(testNear(block->value, helloWidth));

    // NOTE: The button's label is glyphs from the atlas, cut by a clip inside the button.
    u32 labelCommands = 0;
    UiRect button = ui->last->widgets[1].rect;
    for (u32 i = 0; i < g_TestDrawList.commandCount; i += 1)
    {
        DrawCommand* command = &g_TestDrawList.commands[i];
        b32 inButton = command->clip.y0 >= (i32)button.y && command->clip.y1 <= (i32)(button.y + button.h);
        if (command->texture == text->texture && command->indexCount > 0 && inButton)
        {
            labelCommands += 1;
            Expect(command->clip.x1 <= (i32)(button.x + button.w));
        }
    }
    ExpectEq(labelCommands, 1);
}
