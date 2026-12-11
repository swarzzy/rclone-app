// UI IDs, layout and the script parser (Ui.c, UiScript.c).

static DrawList g_TestDrawList;
static UiContext g_TestUi;

static PlatformInput testUiInput(f32 dpiScale)
{
    PlatformInput input = {0};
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
    PlatformInput input = testUiInput(1.0f);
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
    PlatformInput input = testUiInput(1.0f);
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
    PlatformInput input = testUiInput(1.0f);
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
    PlatformInput input = testUiInput(2.0f);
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

static void testUiScrollFrame(UiContext* ui, PlatformInput* input, UiScroll* scroll)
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

Test(UiScrollClipsAndMeasures)
{
    UiContext* ui = testUiReset();
    PlatformInput input = testUiInput(1.0f);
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
    PlatformInput input = testUiInput(1.0f);
    input.mouse = MakeVector2(20.0f, 20.0f);
    inputButton(&input.mouseButtons[MouseButton_Left], 1);
    inputButton(&input.mouseButtons[MouseButton_Left], 0);
    uiBegin(ui, &input, &g_TestDrawList);
    b32 clicked = uiButton(ui, Str8Lit("A"), 100);
    uiEnd(ui);
    Expect(clicked);
    ExpectEq(ui->active, 0);

    // NOTE: Pressing on the button and releasing off it is not a click.
    inputEndUpdate(&input);
    inputButton(&input.mouseButtons[MouseButton_Left], 1);
    uiBegin(ui, &input, &g_TestDrawList);
    Expect(!uiButton(ui, Str8Lit("A"), 100));
    uiEnd(ui);
    ExpectEq(ui->active, ui->last->widgets[0].id);
    inputEndUpdate(&input);
    input.mouse = MakeVector2(500.0f, 500.0f);
    inputButton(&input.mouseButtons[MouseButton_Left], 0);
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
