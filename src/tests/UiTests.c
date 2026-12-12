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
    // NOTE: An index scopes ids but isn't a widget, so it isn't a parent.
    ExpectEq(w[0].parent, 0);
    ExpectEq(w[1].parent, 0);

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

Test(UiParentIsContainer)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiItem items[] =
    {
        {.label = Str8Lit("One")},
        {.label = Str8Lit("Two")},
    };
    u32 selected = 0;
    UiScroll outer = {0};
    UiScroll inner = {0};
    ui->popup.owner = uiHash(Str8Lit("D"), 0);
    uiBegin(ui, &input, &g_TestDrawList);
    uiDropdown(ui, Str8Lit("D"), items, ArrayCount(items), &selected, 100);
    uiBeginScroll(ui, Str8Lit("Outer"), &outer, 300, 300);
    uiPushIndex(ui, 0);
    uiBeginScroll(ui, Str8Lit("Inner"), &inner, 200, 100);
    uiButton(ui, Str8Lit("Row"), 0);
    uiEndScroll(ui);
    uiPopId(ui);
    uiButton(ui, Str8Lit("After"), 0);
    uiEndScroll(ui);
    uiButton(ui, Str8Lit("Top"), 0);
    uiEnd(ui);

    // NOTE: Recorded as: items One, Two, then D; Outer, its bar, Inner, its bar, Row, After, Top.
    Require(ui->last->count == 10);
    UiWidget* w = ui->last->widgets;
    u32 dropdown = w[2].id;
    u32 outerId = w[3].id;
    u32 innerId = w[5].id;
    ExpectEq(w[0].parent, dropdown);
    ExpectEq(w[1].parent, dropdown);
    ExpectEq(w[2].parent, 0);
    ExpectEq(w[3].parent, 0);
    ExpectEq(w[4].parent, outerId);
    ExpectEq(w[5].parent, outerId);
    ExpectEq(w[6].parent, innerId);
    ExpectEq(w[7].parent, innerId);
    ExpectEq(w[8].parent, outerId);
    ExpectEq(w[9].parent, 0);
}

Test(UiScriptParse)
{
    static UiScript script;
    u32 errorLine = 0;
    Str8 good = Str8Lit("# comment\n\nclick \"Add folder\"\r\ndrag Bandwidth 30 -2.5\nscroll #0000abcd -3\nkey escape\nframes 4\n"
                        "dump\nexpect Files/Open[2] present\nexpect S value 25.5\nwait Remote flags open,!hot 2.5 \nwait A absent\n"
                        "shot \"build/a shot.png\"\n");
    Require(uiScriptParse(&script, good, &errorLine));
    ExpectEq(script.commandCount, 11);
    ExpectEq(script.commands[0].type, UiCommandType_Click);
    Expect(script.commands[0].target.size == 10 && memcmp(script.commands[0].target.data, "Add folder", 10) == 0);
    ExpectEq(script.commands[0].line, 3);
    Expect(uiStrEq(script.commands[0].text, "click \"Add folder\""));
    Expect(script.commands[1].x == 30.0f && script.commands[1].y == -2.5f);
    ExpectEq(script.commands[2].targetId, 0xabcd);
    Expect(script.commands[2].x == -3.0f);
    ExpectEq(script.commands[3].key, Key_Escape);
    ExpectEq(script.commands[4].count, 4);
    ExpectEq(script.commands[6].type, UiCommandType_Expect);
    ExpectEq(script.commands[6].check, UiCheck_Present);
    Expect(uiStrEq(script.commands[6].target, "Files/Open[2]"));
    ExpectEq(script.commands[7].check, UiCheck_Value);
    Expect(script.commands[7].x == 25.5f);
    ExpectEq(script.commands[8].type, UiCommandType_Wait);
    ExpectEq(script.commands[8].check, UiCheck_Flags);
    ExpectEq(script.commands[8].flagsSet, UiWidgetFlag_Open);
    ExpectEq(script.commands[8].flagsClear, UiWidgetFlag_Hot);
    Expect(script.commands[8].timeout == 2.5f);
    Expect(uiStrEq(script.commands[8].text, "wait Remote flags open,!hot 2.5"));
    ExpectEq(script.commands[9].check, UiCheck_Absent);
    Expect(script.commands[9].timeout == UI_SCRIPT_WAIT_TIMEOUT);
    ExpectEq(script.commands[10].type, UiCommandType_Shot);
    Expect(uiStrEq(script.commands[10].target, "build/a shot.png"));

    Expect(!uiScriptParse(&script, Str8Lit("click A\njump B\n"), &errorLine));
    ExpectEq(errorLine, 2);
    Expect(!uiScriptParse(&script, Str8Lit("drag A 1\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("frames x\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("key f13\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("quit\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("expect A size 3\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("expect A value\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("expect A value 1 2\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("expect A present 2\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("expect A flags open,shiny\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("wait A present soon\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("wait A present 1 2\n"), &errorLine));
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

static b32 testEndsWith(Str8 text, const char* part)
{
    uptr partSize = strlen(part);
    return text.size >= partSize && memcmp(text.data + text.size - partSize, part, partSize) == 0;
}

typedef struct TestScriptScreen
{
    u32 clicks;
    u32 escapes;
    u32 sinceClick; // NOTE: Updates since the first click; "Late" shows up 10 updates after it.
    f32 value;
    UiScroll scroll;
    b32 shotFails;
    u32 shots;
} TestScriptScreen;

// NOTE: One update the way App.c runs it: the script edits a copy of the input, then the screen is built, then the
// frame is "rendered", which takes a requested shot.
static b32 testScriptUpdate(UiContext* ui, UiScript* script, SysInput* input, TestScriptScreen* screen, f64 now)
{
    SysInput frameInput = *input;
    b32 running = uiScriptStep(script, ui, &frameInput, now);
    uiBegin(ui, &frameInput, &g_TestDrawList);
    if (uiButton(ui, Str8Lit("A"), 100))
    {
        screen->clicks += 1;
    }
    if (screen->clicks > 0)
    {
        screen->sinceClick += 1;
    }
    if (screen->sinceClick > 10)
    {
        uiButton(ui, Str8Lit("Late"), 100);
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
    Str8 shot = uiScriptTakeShot(script);
    if (shot.size)
    {
        screen->shots += 1;
        uiScriptShotDone(script, !screen->shotFails);
    }
    return running;
}

// NOTE: Runs the script to its end, 1/60 s of fake clock per update. Returns the updates it took.
static u32 testScriptRun(UiContext* ui, UiScript* script, TestScriptScreen* screen)
{
    SysInput input = testUiInput(1.0f);
    u32 updates = 0;
    while (updates < 1000 && testScriptUpdate(ui, script, &input, screen, (f64)updates / 60.0))
    {
        updates += 1;
    }
    return updates;
}

static u8 g_TestScriptMemory[Megabytes(2)];

static UiScript* testScriptCreate(const char* text, f64 timeout)
{
    MemoryStack stack = mmStackCreate(g_TestScriptMemory, sizeof(g_TestScriptMemory));
    Str8 source =
    {
        .data = (u8*)text,
        .size = strlen(text),
    };
    return uiScriptCreate(&stack, source, timeout);
}

Test(UiScriptDrivesWidgets)
{
    UiContext* ui = testUiReset();
    UiScript* script = testScriptCreate("click A\ndrag S 50 0\nscroll V -2\nkey escape\nframes 3\ndump\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    screen.value = 50.0f;

    // NOTE: 1 update to build a first frame to aim at, click 3, drag 1 + 1 + 8 + 1, scroll 2, key 1, frames 3. Then
    // dump needs no update of its own: it runs in one more, which ends the script.
    ExpectEq(testScriptRun(ui, script, &screen), 22);
    ExpectEq(screen.clicks, 1);
    ExpectEq(screen.escapes, 1);
    // NOTE: The press lands on the handle at 50, then the mouse moves 50 px right along the track.
    Expect(screen.value > 60.0f && screen.value < 100.0f);
    Expect(screen.scroll.offset > 0.0f);
    ExpectEq(uiScriptExitCode(script), 0);

    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "> line 1: click A\n"));
    Expect(testContains(dump, "> line 6: dump\nframe "));
    char line[128];
    stbsp_snprintf(line, sizeof(line), "%08x 00000000 button \"A\" 12 12 100 28 - 0\n", uiHash(Str8Lit("A"), 0));
    Expect(testContains(dump, line));
    Expect(testEndsWith(dump, "\nend pass\n"));
    ExpectEq(uiScriptTakeDump(script).size, 0);
}

Test(UiScriptMissingTargetFails)
{
    UiContext* ui = testUiReset();
    UiScript* script = testScriptCreate("click Missing\nclick A\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    testScriptRun(ui, script, &screen);
    ExpectEq(screen.clicks, 0);
    ExpectEq(uiScriptExitCode(script), 1);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "error line 1: no visible widget \"Missing\"\n"));
    Expect(!testContains(dump, "> line 2"));
    Expect(testEndsWith(dump, "\nend fail\n"));
}

Test(UiScriptBadLineQuits)
{
    UiContext* ui = testUiReset();
    UiScript* script = testScriptCreate("click A\njump B\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    ExpectEq(testScriptRun(ui, script, &screen), 0);
    ExpectEq(screen.clicks, 0);
    ExpectEq(uiScriptExitCode(script), 2);
    Str8 dump = uiScriptTakeDump(script);
    Expect(dump.size == 35 && memcmp(dump.data, "error line 2: bad command\nend fail\n", 35) == 0);
}

Test(UiScriptExpectStopsAtFailure)
{
    UiContext* ui = testUiReset();
    UiScript* script = testScriptCreate("expect A present\nexpect S value 50\nexpect Missing absent\n"
                                        "expect A flags !hot,!active\nexpect S value 51\nclick A\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    screen.value = 50.0f;
    testScriptRun(ui, script, &screen);
    ExpectEq(screen.clicks, 0);
    ExpectEq(uiScriptExitCode(script), 1);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "> line 4: expect A flags !hot,!active\n> line 5: expect S value 51\n"));
    char line[160];
    stbsp_snprintf(line, sizeof(line), "fail line 5: expected value 51, got 50\n%08x 00000000 slider \"S\"",
                   uiHash(Str8Lit("S"), 0));
    Expect(testContains(dump, line));
    Expect(!testContains(dump, "> line 6"));
    Expect(testEndsWith(dump, "\nend fail\n"));
}

Test(UiScriptWait)
{
    UiContext* ui = testUiReset();
    UiScript* script = testScriptCreate("click A\nwait Late present\nexpect Late value 0\nwait Gone present 0.5\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    u32 updates = testScriptRun(ui, script, &screen);
    // NOTE: 1 + click 3, about 10 waiting for Late, then 30 (0.5 s) waiting for Gone.
    Expect(updates >= 1 + 3 + 10 + 30 && updates <= 1 + 3 + 12 + 32);
    ExpectEq(uiScriptExitCode(script), 1);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "> line 4: wait Gone present 0.5\nfail line 4: expected present, got absent\nend fail\n"));
}

Test(UiScriptRunTimeout)
{
    UiContext* ui = testUiReset();
    UiScript* script = testScriptCreate("frames 1000\n", 1.0);
    Require(script);
    TestScriptScreen screen = {0};
    u32 updates = testScriptRun(ui, script, &screen);
    Expect(updates >= 60 && updates <= 62);
    ExpectEq(uiScriptExitCode(script), 2);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testEndsWith(dump, "error: timeout, the script ran over 1 s\nend fail\n"));
}

Test(UiScriptShot)
{
    UiContext* ui = testUiReset();
    UiScript* script = testScriptCreate("shot a.png\nexpect A present\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    testScriptRun(ui, script, &screen);
    ExpectEq(screen.shots, 1);
    ExpectEq(uiScriptExitCode(script), 0);

    ui = testUiReset();
    script = testScriptCreate("shot a.png\nexpect A present\n", 60.0);
    Require(script);
    screen = (TestScriptScreen){0};
    screen.shotFails = 1;
    testScriptRun(ui, script, &screen);
    ExpectEq(screen.shots, 1);
    ExpectEq(uiScriptExitCode(script), 1);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "error line 1: can't write the shot \"a.png\"\nend fail\n"));
}

// NOTE: The widget a target finds in the last frame, 0 when none.
static const UiWidget* testFind(UiContext* ui, const char* target)
{
    UiCommand command =
    {
        .target =
        {
            .data = (u8*)target,
            .size = strlen(target),
        },
    };
    return uiScriptFind(ui, &command);
}

static void testLocatorFrame(UiContext* ui, SysInput* input, UiScroll* outer, UiScroll* inner)
{
    uiBegin(ui, input, &g_TestDrawList);
    uiBeginScroll(ui, Str8Lit("Outer"), outer, 300, 300);
    uiBeginScroll(ui, Str8Lit("V"), inner, 200, 60);
    for (u32 i = 0; i < 5; i += 1)
    {
        uiPushIndex(ui, i);
        uiButton(ui, Str8Lit("Row"), 0);
        uiPopId(ui);
    }
    uiEndScroll(ui);
    uiEndScroll(ui);
    uiButton(ui, Str8Lit("Row"), 100);
    uiEnd(ui);
}

Test(UiScriptLocators)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiScroll outer = {0};
    UiScroll inner = {0};
    testLocatorFrame(ui, &input, &outer, &inner);
    // NOTE: Scrolled so the first rows of V are hidden above its top.
    inner.offset = 100.0f;
    testLocatorFrame(ui, &input, &outer, &inner);

    const UiWidget* first = testFind(ui, "Row[0]");
    Require(first);
    Expect(first->flags & UiWidgetFlag_Hidden);
    const UiWidget* row = testFind(ui, "Row");
    Require(row);
    ExpectEq(row->flags & UiWidgetFlag_Hidden, 0);
    const UiWidget* v = testFind(ui, "V");
    Require(v);
    ExpectEq(row->parent, v->id);
    Expect(row != first);

    Expect(testFind(ui, "V/Row") == row);
    Expect(testFind(ui, "Outer/Row") == row);
    Expect(testFind(ui, "Outer/V/Row[0]") == first);
    const UiWidget* fifth = testFind(ui, "Outer/V/Row[4]");
    Require(fifth);
    ExpectEq(fifth->parent, v->id);
    Expect(fifth != row && fifth != first);
    const UiWidget* top = testFind(ui, "Row[5]");
    Require(top);
    ExpectEq(top->parent, 0);
    Expect(testFind(ui, "Row[6]") == 0);
    Expect(testFind(ui, "V/Outer/Row") == 0);
    Expect(testFind(ui, "Missing/Row") == 0);
    Expect(testFind(ui, "V/Row[5]") == 0);

    UiCommand byId =
    {
        .target = Str8Lit("#id"),
        .targetId = fifth->id,
    };
    Expect(uiScriptFind(ui, &byId) == fifth);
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

// Text fields and the clipboard.

static u8 g_TestFieldBytes[64];

static UiTextBuffer testField(const char* initial, uptr capacity)
{
    Assert(capacity <= sizeof(g_TestFieldBytes));
    UiTextBuffer text =
    {
        .data = g_TestFieldBytes,
        .size = strlen(initial),
        .capacity = capacity,
    };
    memcpy(text.data, initial, text.size);
    return text;
}

static b32 testFieldIs(UiTextBuffer* text, const char* expected)
{
    uptr size = strlen(expected);
    return text->size == size && memcmp(text->data, expected, size) == 0;
}

// NOTE: One update: the field "F" (300 wide at 12, 12; 100 high when multiline), then a button "B" below it. The
// input's edges are cleared afterwards, the way the platform layer does. Returns what uiTextField returned.
static b32 testFieldFrame(UiContext* ui, SysInput* input, UiTextBuffer* text, u32 flags)
{
    f32 height = 0.0f;
    if (flags & UiTextFlag_Multiline)
    {
        height = 100.0f;
    }
    uiBegin(ui, input, &g_TestDrawList);
    b32 changed = uiTextField(ui, Str8Lit("F"), text, flags, 300, height);
    uiButton(ui, Str8Lit("B"), 100);
    uiEnd(ui);
    inpEndUpdate(input);
    return changed;
}

static void testFieldClick(UiContext* ui, SysInput* input, UiTextBuffer* text, u32 flags, f32 x, f32 y)
{
    input->mouse = MakeVector2(x, y);
    inpButton(&input->mouseButtons[MouseButton_Left], 1);
    testFieldFrame(ui, input, text, flags);
    inpButton(&input->mouseButtons[MouseButton_Left], 0);
    testFieldFrame(ui, input, text, flags);
}

// NOTE: Presses key for one update with the modifier held (Key_None for none).
static b32 testFieldKey(UiContext* ui, SysInput* input, UiTextBuffer* text, u32 flags, Key modifier, Key key)
{
    if (modifier != Key_None)
    {
        inpButton(&input->keys[modifier], 1);
    }
    inpButton(&input->keys[key], 1);
    inpButton(&input->keys[key], 0);
    b32 changed = testFieldFrame(ui, input, text, flags);
    if (modifier != Key_None)
    {
        inpButton(&input->keys[modifier], 0);
    }
    return changed;
}

static b32 testFieldType(UiContext* ui, SysInput* input, UiTextBuffer* text, u32 flags, const char* typed)
{
    input->textSize = (u32)strlen(typed);
    memcpy(input->text, typed, input->textSize);
    return testFieldFrame(ui, input, text, flags);
}

static b32 testClipboardIs(UiContext* ui, const char* expected)
{
    uptr size = strlen(expected);
    return ui->clipboardSize == size && memcmp(ui->clipboard, expected, size) == 0;
}

Test(UiFieldInsertFiltersAndCuts)
{
    UiContext* ui = testUiReset();
    UiFocusedField* field = &ui->field;
    UiTextBuffer text = testField("ab", 8);
    uiFieldLoad(field, &text);
    field->caret = 1;
    field->anchor = 1;
    // NOTE: A single line drops '\r', '\n' and other control characters.
    Expect(uiFieldInsert(field, Str8Lit("x\r\n\ty"), text.capacity, 0));
    uiFieldStore(field, &text);
    Expect(testFieldIs(&text, "axyb"));
    ExpectEq(field->caret, 3);
    ExpectEq(field->anchor, 3);

    // NOTE: Multiline keeps '\n' and still drops '\r'.
    Expect(uiFieldInsert(field, Str8Lit("\r\n"), text.capacity, 1));
    uiFieldStore(field, &text);
    Expect(testFieldIs(&text, "axy\nb"));

    // NOTE: The selection is replaced, whichever way it was made.
    field->caret = 0;
    field->anchor = 4;
    Expect(uiFieldInsert(field, Str8Lit("Z"), text.capacity, 0));
    uiFieldStore(field, &text);
    Expect(testFieldIs(&text, "Zb"));
    ExpectEq(field->caret, 1);

    // NOTE: Insertion stops at the first character whose UTF-8 doesn't fit: 2 bytes left, so "x" goes in and the 2-byte
    // e-acute doesn't.
    text = testField("abcdef", 8);
    uiFieldLoad(field, &text);
    field->caret = 6;
    field->anchor = 6;
    Expect(uiFieldInsert(field, Str8Lit("x\xC3\xA9"), text.capacity, 0));
    Expect(!uiFieldInsert(field, Str8Lit("\xC3\xA9"), text.capacity, 0));
    field->caret = 0;
    field->anchor = 0;
    Expect(!uiFieldInsert(field, Str8Lit("\xE2\x82\xAC"), text.capacity, 0));
    Expect(uiFieldInsert(field, Str8Lit("1"), text.capacity, 0));
    uiFieldStore(field, &text);
    Expect(testFieldIs(&text, "1abcdefx"));
    ExpectEq(field->caret, 1);

    // NOTE: A character is one index whatever its UTF-8 size; broken UTF-8 loads as U+FFFD, which is cut on the way back
    // when it no longer fits.
    text = testField("h\xC3\xA9\xE2\x82\xAC", 8);
    uiFieldLoad(field, &text);
    ExpectEq(field->charCount, 3);
    ExpectEq(field->byteCount, 6);
    ExpectEq(field->chars[1], 0xE9);
    text = testField("a\x80", 2);
    uiFieldLoad(field, &text);
    ExpectEq(field->chars[1], UTF8_REPLACEMENT);
    uiFieldStore(field, &text);
    Expect(testFieldIs(&text, "a"));
}

Test(UiTextFieldFocus)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiTextBuffer text = testField("", 32);
    testFieldFrame(ui, &input, &text, 0);
    u32 id = ui->last->widgets[0].id;
    ExpectEq(ui->last->widgets[0].type, UiWidgetType_TextField);
    ExpectEq(ui->field.id, 0);

    // NOTE: Typing goes nowhere until a click focuses the field.
    Expect(!testFieldType(ui, &input, &text, 0, "x"));
    Expect(testFieldIs(&text, ""));
    testFieldClick(ui, &input, &text, 0, 50, 20);
    ExpectEq(ui->field.id, id);
    Expect(ui->last->widgets[0].flags & UiWidgetFlag_Focused);
    Expect(testFieldType(ui, &input, &text, 0, "x"));
    Expect(testFieldIs(&text, "x"));

    // NOTE: A click elsewhere unfocuses, and so does Escape.
    testFieldClick(ui, &input, &text, 0, 50, 60);
    ExpectEq(ui->field.id, 0);
    Expect(!(ui->last->widgets[0].flags & UiWidgetFlag_Focused));
    testFieldClick(ui, &input, &text, 0, 50, 20);
    ExpectEq(ui->field.id, id);
    testFieldKey(ui, &input, &text, 0, Key_None, Key_Escape);
    ExpectEq(ui->field.id, 0);

    // NOTE: A field that isn't drawn loses the focus.
    testFieldClick(ui, &input, &text, 0, 50, 20);
    uiBegin(ui, &input, &g_TestDrawList);
    uiEnd(ui);
    ExpectEq(ui->field.id, 0);
}

Test(UiTextFieldEditing)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiTextBuffer text = testField("", 32);
    testFieldFrame(ui, &input, &text, 0);
    testFieldClick(ui, &input, &text, 0, 50, 20);

    testFieldType(ui, &input, &text, 0, "h\xC3\xA9llo");
    Expect(testFieldIs(&text, "h\xC3\xA9llo"));
    ExpectEq(ui->field.caret, 5);
    Expect(testFieldKey(ui, &input, &text, 0, Key_None, Key_Backspace));
    Expect(testFieldIs(&text, "h\xC3\xA9ll"));
    // NOTE: Indices are characters: two lefts from the end land after the e-acute.
    testFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    testFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    ExpectEq(ui->field.caret, 2);
    testFieldKey(ui, &input, &text, 0, Key_None, Key_Backspace);
    Expect(testFieldIs(&text, "hll"));
    testFieldKey(ui, &input, &text, 0, Key_None, Key_Home);
    ExpectEq(ui->field.caret, 0);
    testFieldKey(ui, &input, &text, 0, Key_None, Key_Delete);
    Expect(testFieldIs(&text, "ll"));
    // NOTE: Nothing to delete is no change.
    Expect(!testFieldKey(ui, &input, &text, 0, Key_None, Key_Backspace));
    testFieldKey(ui, &input, &text, 0, Key_None, Key_End);
    ExpectEq(ui->field.caret, 2);

    // NOTE: Shift extends the selection; Left without shift collapses it to its left end.
    testFieldKey(ui, &input, &text, 0, Key_Shift, Key_Left);
    ExpectEq(ui->field.caret, 1);
    ExpectEq(ui->field.anchor, 2);
    testFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    ExpectEq(ui->field.caret, 1);
    ExpectEq(ui->field.anchor, 1);

    // NOTE: Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V.
    testFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_A);
    ExpectEq(ui->field.anchor, 0);
    ExpectEq(ui->field.caret, 2);
    testFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_C);
    Expect(testClipboardIs(ui, "ll"));
    ExpectEq(uiGetCopiedText(ui).size, 2);
    Expect(testFieldIs(&text, "ll"));
    testFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_X);
    Expect(testFieldIs(&text, ""));
    ExpectEq(uiGetCopiedText(ui).size, 2);
    testFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_V);
    testFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, "llll"));
    ExpectEq(uiGetCopiedText(ui).size, 0);

    // NOTE: AltGr is Ctrl+Alt: no shortcut, but its letters type.
    inpButton(&input.keys[Key_Alt], 1);
    Expect(!uiWantsPaste(ui, &input));
    testFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, "llll"));
    inpButton(&input.keys[Key_Ctrl], 1);
    testFieldType(ui, &input, &text, 0, "\xE2\x82\xAC");
    Expect(testFieldIs(&text, "llll\xE2\x82\xAC"));
    inpButton(&input.keys[Key_Ctrl], 0);
    inpButton(&input.keys[Key_Alt], 0);

    // NOTE: The app asks for the OS clipboard only for a Ctrl+V into a focused field.
    inpButton(&input.keys[Key_Ctrl], 1);
    inpButton(&input.keys[Key_V], 1);
    Expect(uiWantsPaste(ui, &input));
    inpEndUpdate(&input);
    inpButton(&input.keys[Key_V], 0);
    inpButton(&input.keys[Key_Ctrl], 0);
    uiSetClipboard(ui, Str8Lit("pasted"));
    Expect(testClipboardIs(ui, "pasted"));
}

Test(UiTextFieldPassword)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiTextBuffer text = testField("", 32);
    u32 flags = UiTextFlag_Password;
    testFieldFrame(ui, &input, &text, flags);
    testFieldClick(ui, &input, &text, flags, 50, 20);
    testFieldType(ui, &input, &text, flags, "s\xC3\xA9" "cret");
    Expect(testFieldIs(&text, "s\xC3\xA9" "cret"));

    // NOTE: Never copied or cut, and recorded as one star per character.
    testFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_A);
    testFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_C);
    Expect(testClipboardIs(ui, ""));
    ExpectEq(uiGetCopiedText(ui).size, 0);
    testFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_X);
    Expect(testFieldIs(&text, "s\xC3\xA9" "cret"));
    Str8 recorded = ui->last->widgets[0].text;
    Expect(recorded.size == 6 && memcmp(recorded.data, "******", 6) == 0);

    // NOTE: Paste works.
    uiSetClipboard(ui, Str8Lit("x"));
    testFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, "x"));
}

Test(UiTextFieldMultiline)
{
    UiContext* ui = testUiReset();
    SysInput input = testUiInput(1.0f);
    UiTextBuffer text = testField("", 32);
    u32 flags = UiTextFlag_Multiline;
    testFieldFrame(ui, &input, &text, flags);
    testFieldClick(ui, &input, &text, flags, 50, 20);
    testFieldType(ui, &input, &text, flags, "ab");
    testFieldKey(ui, &input, &text, flags, Key_None, Key_Enter);
    testFieldType(ui, &input, &text, flags, "cd");
    Expect(testFieldIs(&text, "ab\ncd"));

    // NOTE: Home and End are the line's; Up and Down move between lines. Without a font every x is 0, which every
    // character boundary matches, so they land at the line's end (UiTextFieldHitTest checks the x with a font).
    testFieldKey(ui, &input, &text, flags, Key_None, Key_Home);
    ExpectEq(ui->field.caret, 3);
    testFieldKey(ui, &input, &text, flags, Key_None, Key_Up);
    ExpectEq(ui->field.caret, 2);
    testFieldKey(ui, &input, &text, flags, Key_None, Key_Home);
    ExpectEq(ui->field.caret, 0);
    testFieldKey(ui, &input, &text, flags, Key_None, Key_Down);
    ExpectEq(ui->field.caret, 5);
    testFieldKey(ui, &input, &text, flags, Key_Shift, Key_Up);
    ExpectEq(ui->field.caret, 2);
    ExpectEq(ui->field.anchor, 5);
    testFieldKey(ui, &input, &text, flags, Key_None, Key_End);
    testFieldKey(ui, &input, &text, flags, Key_None, Key_Down);
    ExpectEq(ui->field.caret, 5);

    uiSetClipboard(ui, Str8Lit("1\r\n2"));
    testFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, "ab\ncd1\n2"));

    // NOTE: A single-line field ignores Enter and strips pasted newlines.
    text = testField("", 32);
    testFieldFrame(ui, &input, &text, 0);
    testFieldClick(ui, &input, &text, 0, 50, 20);
    testFieldKey(ui, &input, &text, 0, Key_None, Key_Enter);
    testFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, "12"));
}

// NOTE: A context with Roboto for its labels, so text has widths.
static UiContext* testUiWithFont(void)
{
    UiContext* ui = testUiReset();
    ui->text = testText();
    ui->font = g_TestRoboto;
    return ui;
}

Test(UiTextFieldHitTest)
{
    UiContext* ui = testUiWithFont();
    Require(ui->text);
    SysInput input = testUiInput(1.0f);
    UiTextBuffer text = testField("hello world", 32);
    testFieldFrame(ui, &input, &text, 0);
    TextStyle style = uiFieldStyle(ui);
    // NOTE: The text starts at the field's x (12) plus a padding of 6.
    f32 left = 18.0f;
    f32 hel = testWidth(ui->text, "hel", &style);
    f32 hell = testWidth(ui->text, "hell", &style);
    Require(hell > hel && hel > 0.0f);

    // NOTE: A click lands on the nearest character boundary.
    testFieldClick(ui, &input, &text, 0, left + hel + 0.3f * (hell - hel), 20);
    ExpectEq(ui->field.caret, 3);
    testFieldClick(ui, &input, &text, 0, left + hel + 0.7f * (hell - hel), 20);
    ExpectEq(ui->field.caret, 4);
    testFieldClick(ui, &input, &text, 0, left - 4.0f + 1.0f, 20);
    ExpectEq(ui->field.caret, 0);
    testFieldClick(ui, &input, &text, 0, 300, 20);
    ExpectEq(ui->field.caret, 11);

    // NOTE: A drag selects from the press to the mouse.
    input.mouse = MakeVector2(left + 1.0f, 20);
    inpButton(&input.mouseButtons[MouseButton_Left], 1);
    testFieldFrame(ui, &input, &text, 0);
    input.mouse = MakeVector2(left + hel, 20);
    testFieldFrame(ui, &input, &text, 0);
    inpButton(&input.mouseButtons[MouseButton_Left], 0);
    testFieldFrame(ui, &input, &text, 0);
    ExpectEq(ui->field.anchor, 0);
    ExpectEq(ui->field.caret, 3);

    // NOTE: Multiline: the second line is one line height lower; Up keeps the x.
    text = testField("hello\nhello", 32);
    u32 flags = UiTextFlag_Multiline;
    testFieldFrame(ui, &input, &text, flags);
    f32 lineH = uiFieldLineHeight(ui);
    f32 top = 12.0f + 6.0f;
    testFieldClick(ui, &input, &text, flags, left + hel + 1.0f, top + 1.5f * lineH);
    ExpectEq(ui->field.caret, 9);
    testFieldKey(ui, &input, &text, flags, Key_None, Key_Up);
    ExpectEq(ui->field.caret, 3);
}

Test(UiTextFieldScrollsToCaret)
{
    UiContext* ui = testUiWithFont();
    Require(ui->text);
    SysInput input = testUiInput(1.0f);
    UiTextBuffer text = testField("", 64);
    testFieldFrame(ui, &input, &text, 0);
    testFieldClick(ui, &input, &text, 0, 50, 20);
    testFieldType(ui, &input, &text, 0, "a long line that is much wider than the field it is in");
    TextStyle style = uiFieldStyle(ui);
    f32 width = testWidth(ui->text, "a long line that is much wider than the field it is in", &style);
    Require(width > 300.0f);
    // NOTE: The caret at the end stays inside the 288 pixels between the paddings.
    Expect(ui->field.scroll.x > 0.0f);
    Expect(width - ui->field.scroll.x <= 288.0f);
    Expect(width - ui->field.scroll.x > 250.0f);
    testFieldKey(ui, &input, &text, 0, Key_None, Key_Home);
    Expect(ui->field.scroll.x == 0.0f);
}

Test(UiScriptTextCommands)
{
    static UiScript script;
    u32 errorLine = 0;
    Str8 good = Str8Lit("type \"a \\\"b\\\" \\\\ \\n\"\nkey ctrl+a\nkey ctrl+shift+left\nkey backspace\nkey delete\nkey home\n"
                        "key end\nexpect F text \"x\\\"\"\n");
    Require(uiScriptParse(&script, good, &errorLine));
    ExpectEq(script.commandCount, 8);
    ExpectEq(script.commands[0].type, UiCommandType_Type);
    ExpectEq(script.commands[1].key, Key_A);
    ExpectEq(script.commands[1].modifiers, 1u << Key_Ctrl);
    ExpectEq(script.commands[2].key, Key_Left);
    ExpectEq(script.commands[2].modifiers, (1u << Key_Ctrl) | (1u << Key_Shift));
    ExpectEq(script.commands[3].key, Key_Backspace);
    ExpectEq(script.commands[7].check, UiCheck_Text);

    // NOTE: type unescapes into the typed text.
    SysInput input = {0};
    uiScriptType(&script.commands[0], &input);
    Expect(input.textSize == 9 && memcmp(input.text, "a \"b\" \\ \n", 9) == 0);

    // NOTE: A key with modifiers presses exactly those keys (F5 shares Ctrl's bit modulo 32).
    SysInput keyInput = {0};
    uiScriptRun(&script, &g_TestUi, &script.commands[1], &keyInput, 0.0);
    ExpectEq(keyInput.keys[Key_A].pressCount, 1);
    Expect(keyInput.keys[Key_Ctrl].down);
    ExpectEq(keyInput.keys[Key_F1 + 4].pressCount, 0);

    // NOTE: The text check and the dump use the same escapes.
    UiWidget field =
    {
        .type = UiWidgetType_TextField,
        .label = Str8Lit("F"),
        .text = Str8Lit("x\""),
    };
    Expect(uiScriptTextEq(script.commands[7].expected, field.text));
    Expect(!uiScriptTextEq(script.commands[7].expected, Str8Lit("x")));
    Expect(!uiScriptTextEq(script.commands[7].expected, Str8Lit("x\"y")));
    script.dumpSize = 0;
    field.text = Str8Lit("a\"b\\c\nd");
    uiScriptDumpWidget(&script, &field);
    Str8 dump =
    {
        .data = script.dump,
        .size = script.dumpSize,
    };
    Expect(testEndsWith(dump, " - \"a\\\"b\\\\c\\nd\"\n"));

    // NOTE: Last: a failed parse leaves the commands half written.
    Expect(!uiScriptParse(&script, Str8Lit("type\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("key ctrl+\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("key ctrl+bogus\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("expect F text\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("expect F text \"a\\\"\n"), &errorLine));
}
