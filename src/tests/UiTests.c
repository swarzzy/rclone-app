// UI IDs, layout, and the script channel (Ui.c, UiScript.c).

static DrawList g_TestDrawList;
static UiContext g_TestUi;

static SysInput testMakeUiInput(f32 dpiScale)
{
    SysInput input = {0};
    input.windowWidth = 800;
    input.windowHeight = 600;
    input.dpiScale = dpiScale;
    input.mouse = MakeVector2(-1.0f, -1.0f);
    return input;
}

static UiContext* testResetUi(void)
{
    memset(&g_TestUi, 0, sizeof(g_TestUi));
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
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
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
    UiWidget* widgets = ui->last->widgets;
    ExpectEq(widgets[0].id, uiHash(Str8Lit("Open"), 0));
    Expect(widgets[1].id != widgets[0].id);
    Expect(widgets[2].id != widgets[1].id && widgets[2].id != widgets[0].id);
    // NOTE: An index scopes ids but isn't a widget, so it isn't a parent.
    ExpectEq(widgets[0].parentId, 0);
    ExpectEq(widgets[1].parentId, 0);

    // NOTE: The same calls next frame give the same ids, so hot/active state carries over.
    u32 first = widgets[1].id;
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
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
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
    UiWidget* widgets = ui->last->widgets;
    // NOTE: 12 padding, 28 high buttons, 6 spacing; the window is 800 wide, so the content is 776.
    ExpectEq(widgets[0].rect.x, 12);
    ExpectEq(widgets[0].rect.y, 12);
    ExpectEq(widgets[0].rect.w, 100);
    ExpectEq(widgets[0].rect.h, 28);
    ExpectEq(widgets[1].rect.x, 12);
    ExpectEq(widgets[1].rect.y, 46);
    ExpectEq(widgets[2].rect.x, 118);
    ExpectEq(widgets[2].rect.y, 46);
    ExpectEq(widgets[2].rect.w, 776 - 106);
    ExpectEq(widgets[3].rect.y, 80);
    ExpectEq(widgets[3].rect.w, 776);
    ExpectEq(widgets[3].rect.h, 20);
}

Test(UiLayoutEmptyRowTakesNoSpace)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginRow(ui);
    uiEndRow(ui);
    uiButton(ui, Str8Lit("A"), 100);
    uiEnd(ui);
    ExpectEq(ui->last->widgets[0].rect.y, 12);
}

Test(UiLayoutScalesWithDpi)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(2.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiButton(ui, Str8Lit("A"), 100);
    uiButton(ui, Str8Lit("B"), 100);
    uiEnd(ui);

    UiWidget* widgets = ui->last->widgets;
    ExpectEq(widgets[0].rect.x, 24);
    ExpectEq(widgets[0].rect.w, 200);
    ExpectEq(widgets[0].rect.h, 56);
    ExpectEq(widgets[1].rect.y, 24 + 56 + 12);
}

static void testRunScrollFrame(UiContext* ui, SysInput* input, UiScroll* scroll)
{
    uiBegin(ui, input, &g_TestDrawList);
    uiBeginScroll(ui, Str8Lit("List"), scroll, 200, 100, 6.0f);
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
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiScroll scroll = {0};
    uiBegin(ui, &input, &g_TestDrawList);
    uiButton(ui, Str8Lit("A"), 100);
    uiBeginScroll(ui, Str8Lit("V"), &scroll, 0, 0, 6.0f);
    uiEndScroll(ui);
    uiEnd(ui);

    // NOTE: Starts below A (12 + 28 + 6) and ends at the bottom padding: 600 - 12 - 46.
    UiWidget* widgets = ui->last->widgets;
    ExpectEq(widgets[1].type, UiWidgetType_Scroll);
    ExpectEq(widgets[1].rect.y, 46);
    ExpectEq(widgets[1].rect.h, 542);
    ExpectEq(widgets[1].rect.w, 776);
}

Test(UiLayoutRowTakesTallestHeight)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    f32 value = 0.0f;
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginRow(ui);
    uiSlider(ui, Str8Lit("S"), &value, 0.0f, 1.0f, 200);
    uiButton(ui, Str8Lit("B"), 100);
    uiEndRow(ui);
    uiButton(ui, Str8Lit("C"), 100);
    uiEnd(ui);

    UiWidget* widgets = ui->last->widgets;
    ExpectEq(widgets[0].rect.y, 12);
    ExpectEq(widgets[0].rect.h, 20);
    ExpectEq(widgets[1].rect.x, 12 + 200 + 6);
    // NOTE: The row is 28 high (the button), not 20 (the slider, which came first).
    ExpectEq(widgets[2].rect.y, 12 + 28 + 6);
}

Test(UiLayoutRowOverflowGivesZeroWidth)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginRow(ui);
    uiButton(ui, Str8Lit("A"), 900);
    uiButton(ui, Str8Lit("B"), 0);
    uiEndRow(ui);
    uiEnd(ui);

    UiWidget* widgets = ui->last->widgets;
    ExpectEq(widgets[0].rect.w, 900);
    ExpectEq(widgets[1].rect.w, 0);
}

Test(UiLayoutFractionalDpiFloors)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.75f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiButton(ui, Str8Lit("A"), 100);
    uiBeginRow(ui);
    uiButton(ui, Str8Lit("B"), 100);
    uiButton(ui, Str8Lit("C"), 100);
    uiEndRow(ui);
    uiEnd(ui);

    // NOTE: Padding 21, size 175 x 49, spacing 10.5: positions land on halves and round down.
    UiWidget* widgets = ui->last->widgets;
    ExpectEq(widgets[0].rect.x, 21);
    ExpectEq(widgets[0].rect.w, 175);
    ExpectEq(widgets[0].rect.h, 49);
    ExpectEq(widgets[1].rect.y, 80);
    ExpectEq(widgets[2].rect.x, 206);
}

Test(UiLayoutRowInScrollview)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiScroll scroll = {0};
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginScroll(ui, Str8Lit("V"), &scroll, 300, 200, 6.0f);
    uiBeginRow(ui);
    uiButton(ui, Str8Lit("A"), 100);
    uiButton(ui, Str8Lit("B"), 0);
    uiEndRow(ui);
    uiButton(ui, Str8Lit("C"), 0);
    uiEndScroll(ui);
    uiEnd(ui);

    // NOTE: The view's content is 290 wide (300 minus a 10 scrollbar), padded by 6: x 18, width 278.
    Require(ui->last->count == 5);
    UiWidget* widgets = ui->last->widgets;
    ExpectEq(widgets[2].rect.x, 18);
    ExpectEq(widgets[2].rect.y, 18);
    ExpectEq(widgets[3].rect.x, 18 + 100 + 6);
    ExpectEq(widgets[3].rect.w, 278 - 106);
    ExpectEq(widgets[4].rect.y, 18 + 28 + 6);
    ExpectEq(widgets[4].rect.w, 278);
}

Test(UiScrollClipsAndMeasures)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiScroll scroll = {0};
    testRunScrollFrame(ui, &input, &scroll);
    // NOTE: 6 padding, five 28 rows with 6 between, 6 padding.
    Expect(scroll.contentHeight == 6.0f + 5.0f * 28.0f + 4.0f * 6.0f + 6.0f);
    UiWidget* widgets = ui->last->widgets;
    Require(ui->last->count == 7);
    ExpectEq(widgets[0].type, UiWidgetType_Scroll);
    ExpectEq(widgets[1].type, UiWidgetType_Scrollbar);
    ExpectEq(widgets[2].rect.y, 12 + 6);
    // NOTE: The fourth row starts at 18 + 3 * 34 = 120, below the 112 bottom of the view.
    ExpectEq(widgets[5].flags & UiWidgetFlag_Hidden, UiWidgetFlag_Hidden);
    ExpectEq(widgets[4].flags & UiWidgetFlag_Hidden, 0);

    // NOTE: The wheel goes to the scrollview the mouse was over last frame, and stops at the end of the content.
    input.mouse = MakeVector2(50.0f, 50.0f);
    testRunScrollFrame(ui, &input, &scroll);
    input.wheel = -10.0f;
    testRunScrollFrame(ui, &input, &scroll);
    Expect(scroll.offset == scroll.contentHeight - 100.0f);
    ExpectEq(ui->last->widgets[2].rect.y, 12 + 6 - (i32)scroll.offset);
}

static void testRunListFrame(UiContext* ui, SysInput* input, UiScroll* scroll, u32 rowCount)
{
    uiBegin(ui, input, &g_TestDrawList);
    uiBeginScroll(ui, Str8Lit("List"), scroll, 200, 100, 6.0f);
    UiList list = uiBeginList(ui, rowCount, 28);
    for (u32 i = list.first; i < list.end; i += 1)
    {
        uiPushIndex(ui, i);
        uiButton(ui, Str8Lit("Row"), 0);
        uiPopId(ui);
    }
    uiEndList(ui, list);
    uiEndScroll(ui);
    uiEnd(ui);
}

Test(UiListMakesOnlyRowsInView)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiScroll scroll = {0};
    // NOTE: Far more rows than UI_MAX_WIDGETS. A row is a 28 high button plus 6 spacing; the view is 100 high at y 12, its
    // content starts at 18.
    testRunListFrame(ui, &input, &scroll, 10000);
    Expect(scroll.contentHeight == 6.0f + 10000.0f * 34.0f - 6.0f + 6.0f);
    ExpectEq(ui->last->count, 2 + 3);
    ExpectEq(ui->last->widgets[2].rect.y, 18);
    ExpectEq(ui->last->widgets[4].rect.y, 18 + 2 * 34);

    // NOTE: Scrolled so row 500 starts at the content top: row 499 ends at the view's top edge, row 502 is cut.
    scroll.offset = 500.0f * 34.0f;
    testRunListFrame(ui, &input, &scroll, 10000);
    ExpectEq(ui->last->count, 2 + 4);
    ExpectEq(ui->last->widgets[2].rect.y, 18 - 34);
    ExpectEq(ui->last->widgets[3].rect.y, 18);

    // NOTE: A fractional scale: the skipped rows take what made rows would, so rows don't jump as they scroll in.
    input = testMakeUiInput(1.75f);
    UiScroll top = {0};
    scroll = top;
    testRunListFrame(ui, &input, &scroll, 100);
    f32 secondRowY = ui->last->widgets[3].rect.y;
    scroll.offset = 70.0f; // NOTE: Row 0 scrolled out: the first row made is row 1.
    testRunListFrame(ui, &input, &scroll, 100);
    UiWidget* widgets = ui->last->widgets;
    Require(ui->last->count > 3);
    ExpectEq(widgets[2].rect.y, secondRowY - 70);

    testRunListFrame(ui, &input, &scroll, 0);
    ExpectEq(ui->last->count, 2);
}

Test(UiButtonClickInOneUpdate)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    input.mouse = MakeVector2(20.0f, 20.0f);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 1);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 0);
    uiBegin(ui, &input, &g_TestDrawList);
    b32 isClicked = uiButton(ui, Str8Lit("A"), 100);
    uiEnd(ui);
    Expect(isClicked);
    ExpectEq(ui->activeId, 0);

    // NOTE: Pressing on the button and releasing off it is not a click.
    inpEndUpdate(&input);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 1);
    uiBegin(ui, &input, &g_TestDrawList);
    Expect(!uiButton(ui, Str8Lit("A"), 100));
    uiEnd(ui);
    ExpectEq(ui->activeId, ui->last->widgets[0].id);
    inpEndUpdate(&input);
    input.mouse = MakeVector2(500.0f, 500.0f);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 0);
    uiBegin(ui, &input, &g_TestDrawList);
    Expect(!uiButton(ui, Str8Lit("A"), 100));
    uiEnd(ui);
    ExpectEq(ui->activeId, 0);
}

Test(UiCheckboxAndProgressBar)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    input.mouse = MakeVector2(20.0f, 20.0f);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 1);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 0);
    b32 isChecked = 0;
    uiBegin(ui, &input, &g_TestDrawList);
    Expect(uiCheckbox(ui, Str8Lit("Check"), &isChecked, 100));
    uiProgressBar(ui, Str8Lit("Bar"), 1.5f, 100);
    uiEnd(ui);
    Expect(isChecked);
    ExpectEq(ui->last->widgets[0].value, 1.0f);
    // NOTE: A fraction past 1 draws full.
    ExpectEq(ui->last->widgets[1].value, 1.0f);
    ExpectEq(ui->last->widgets[1].type, UiWidgetType_ProgressBar);
}

Test(UiModalBlocksBackgroundInput)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    input.mouse = MakeVector2(20.0f, 20.0f);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 1);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 0);

    uiBeginModalFrame(ui, &input, &g_TestDrawList);
    Expect(!uiButton(ui, Str8Lit("Background"), 100));
    uiBeginModal(ui, Str8Lit("Modal"), 300, 200);
    Expect(!uiButton(ui, Str8Lit("Confirm"), 100));
    uiEndModal(ui);
    uiEnd(ui);

    const UiWidget* background = &ui->last->widgets[0];
    const UiWidget* modal = &ui->last->widgets[1];
    const UiWidget* confirm = &ui->last->widgets[2];
    Expect(!(background->flags & (UiWidgetFlag_Hot | UiWidgetFlag_Active)));
    ExpectEq(modal->type, UiWidgetType_Modal);
    ExpectEq(modal->rect.x, 250);
    ExpectEq(modal->rect.y, 200);
    ExpectEq(confirm->parentId, modal->id);

    inpEndUpdate(&input);
    input.mouse = MakeVector2(confirm->rect.x + 5.0f, confirm->rect.y + 5.0f);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 1);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 0);
    uiBeginModalFrame(ui, &input, &g_TestDrawList);
    Expect(!uiButton(ui, Str8Lit("Background"), 100));
    uiBeginModal(ui, Str8Lit("Modal"), 300, 200);
    Expect(uiButton(ui, Str8Lit("Confirm"), 100));
    uiEndModal(ui);
    uiEnd(ui);
}

Test(UiParentIsContainer)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiItem items[] =
    {
        {.label = Str8Lit("One")},
        {.label = Str8Lit("Two")},
    };
    u32 selectedIndex = 0;
    UiScroll outer = {0};
    UiScroll inner = {0};
    ui->popup.ownerId = uiHash(Str8Lit("D"), 0);
    uiBegin(ui, &input, &g_TestDrawList);
    uiDropdown(ui, Str8Lit("D"), items, ArrayCount(items), &selectedIndex, 100);
    uiBeginScroll(ui, Str8Lit("Outer"), &outer, 300, 300, 6.0f);
    uiPushIndex(ui, 0);
    uiBeginScroll(ui, Str8Lit("Inner"), &inner, 200, 100, 6.0f);
    uiButton(ui, Str8Lit("Row"), 0);
    uiEndScroll(ui);
    uiPopId(ui);
    uiButton(ui, Str8Lit("After"), 0);
    uiEndScroll(ui);
    uiButton(ui, Str8Lit("Top"), 0);
    uiEnd(ui);

    // NOTE: Recorded as: items One, Two, then D; Outer, its bar, Inner, its bar, Row, After, Top.
    Require(ui->last->count == 10);
    UiWidget* widgets = ui->last->widgets;
    u32 dropdownId = widgets[2].id;
    u32 outerId = widgets[3].id;
    u32 innerId = widgets[5].id;
    ExpectEq(widgets[0].parentId, dropdownId);
    ExpectEq(widgets[1].parentId, dropdownId);
    ExpectEq(widgets[2].parentId, 0);
    ExpectEq(widgets[3].parentId, 0);
    ExpectEq(widgets[4].parentId, outerId);
    ExpectEq(widgets[5].parentId, outerId);
    ExpectEq(widgets[6].parentId, innerId);
    ExpectEq(widgets[7].parentId, innerId);
    ExpectEq(widgets[8].parentId, outerId);
    ExpectEq(widgets[9].parentId, 0);
}

Test(UiScriptParse)
{
    static UiScript script;
    u32 errorLine = 0;
    Str8 validSource = Str8Lit("# comment\n\nclick \"Add folder\"\r\ndrag Bandwidth 30 -2.5\nscroll #0000abcd -3\nkey escape\nframes 4\n"
                        "dump\nexpect Files/Open[2] present\nexpect S value 25.5\nwait Remote flags open,!hot 2.5 \nwait A absent\n"
                        "shot \"build/a shot.png\"\ndrop \"a.txt\\nb\"\n");
    Require(uiScriptParse(&script, validSource, &errorLine));
    ExpectEq(script.commandCount, 12);
    ExpectEq(script.commands[0].type, UiCommandType_Click);
    Expect(str8Equals(script.commands[0].target, Str8Lit("Add folder")));
    ExpectEq(script.commands[0].line, 3);
    Expect(uiStrEquals(script.commands[0].text, "click \"Add folder\""));
    Expect(script.commands[1].x == 30.0f && script.commands[1].y == -2.5f);
    ExpectEq(script.commands[2].targetId, 0xabcd);
    Expect(script.commands[2].x == -3.0f);
    ExpectEq(script.commands[3].key, Key_Escape);
    ExpectEq(script.commands[4].count, 4);
    ExpectEq(script.commands[6].type, UiCommandType_Expect);
    ExpectEq(script.commands[6].check, UiCheck_Present);
    Expect(uiStrEquals(script.commands[6].target, "Files/Open[2]"));
    ExpectEq(script.commands[7].check, UiCheck_Value);
    Expect(script.commands[7].x == 25.5f);
    ExpectEq(script.commands[8].type, UiCommandType_Wait);
    ExpectEq(script.commands[8].check, UiCheck_Flags);
    ExpectEq(script.commands[8].flagsSet, UiWidgetFlag_Open);
    ExpectEq(script.commands[8].flagsClear, UiWidgetFlag_Hot);
    Expect(script.commands[8].timeoutSeconds == 2.5f);
    Expect(uiStrEquals(script.commands[8].text, "wait Remote flags open,!hot 2.5"));
    ExpectEq(script.commands[9].check, UiCheck_Absent);
    Expect(script.commands[9].timeoutSeconds == UI_SCRIPT_WAIT_TIMEOUT);
    ExpectEq(script.commands[10].type, UiCommandType_Shot);
    Expect(uiStrEquals(script.commands[10].target, "build/a shot.png"));
    ExpectEq(script.commands[11].type, UiCommandType_Drop);
    Expect(uiStrEquals(script.commands[11].target, "a.txt\\nb"));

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

    Require(uiScriptParse(&script, Str8Lit("click a.txt ctrl+shift\ndialog \"dl\\\\a.txt\\nb.txt\"\n"), &errorLine));
    ExpectEq(script.commands[0].modifiers, (1u << Key_Ctrl) | (1u << Key_Shift));
    // NOTE: The answer waits for the app to take it, unescaped.
    MemoryStack stack = mmStackReserve(Kilobytes(64));
    Str8 answer = {0};
    Expect(!uiScriptTakeDialogAnswer(&script, &stack, &answer));
    uiScriptRun(&script, 0, &script.commands[1], 0, 0.0);
    Expect(uiScriptTakeDialogAnswer(&script, &stack, &answer) && str8Equals(answer, Str8Lit("dl\\a.txt\nb.txt")));
    Expect(!uiScriptTakeDialogAnswer(&script, &stack, &answer));
    sysFreePages(stack.memory);
    Expect(!uiScriptParse(&script, Str8Lit("click A ctrl+meta\n"), &errorLine));
    Expect(!uiScriptParse(&script, Str8Lit("dialog\n"), &errorLine));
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
    u32 clickCount;
    u32 escapeCount;
    u32 updateCountSinceClick; // NOTE: Updates since the first click; "Late" shows up 10 updates after it.
    f32 value;
    UiScroll scroll;
    b32 shouldShotFail;
    u32 shotCount;
} TestScriptScreen;

// NOTE: One update the way Playground.c runs it: the script edits a copy of the input, then the screen is built, then the
// frame is "rendered", which takes a requested shot.
static b32 testUpdateScript(UiContext* ui, UiScript* script, SysInput* input, TestScriptScreen* screen, f64 nowSeconds)
{
    SysInput frameInput = *input;
    b32 isRunning = uiScriptStep(script, ui, &frameInput, nowSeconds);
    uiBegin(ui, &frameInput, &g_TestDrawList);
    b32 isClicked = uiButton(ui, Str8Lit("A"), 100);
    if (isClicked)
    {
        screen->clickCount += 1;
    }
    if (screen->clickCount > 0)
    {
        screen->updateCountSinceClick += 1;
    }
    if (screen->updateCountSinceClick > 10)
    {
        uiButton(ui, Str8Lit("Late"), 100);
    }
    uiSlider(ui, Str8Lit("S"), &screen->value, 0.0f, 100.0f, 200);
    uiBeginScroll(ui, Str8Lit("V"), &screen->scroll, 200, 100, 6.0f);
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
        screen->escapeCount += 1;
    }
    Str8 shot = uiScriptTakeShot(script);
    if (shot.size)
    {
        screen->shotCount += 1;
        uiScriptFinishShot(script, !screen->shouldShotFail);
    }
    return isRunning;
}

// NOTE: Runs the script to its end, 1/60 s of fake clock per update. Returns the updates it took.
static u32 testRunScript(UiContext* ui, UiScript* script, TestScriptScreen* screen)
{
    SysInput input = testMakeUiInput(1.0f);
    u32 updateCount = 0;
    b32 isRunning = 1;
    while (updateCount < 1000 && isRunning)
    {
        isRunning = testUpdateScript(ui, script, &input, screen, (f64)updateCount / 60.0);
        if (isRunning)
        {
            updateCount += 1;
        }
    }
    return updateCount;
}

static u8 g_TestScriptMemory[Megabytes(2)];

static UiScript* testCreateScript(const char* text, f64 timeoutSeconds)
{
    MemoryStack stack = mmStackCreate(g_TestScriptMemory, sizeof(g_TestScriptMemory));
    Str8 source =
    {
        .data = (u8*)text,
        .size = strlen(text),
    };
    return uiScriptCreate(&stack, source, timeoutSeconds);
}

Test(UiScriptDrivesWidgets)
{
    UiContext* ui = testResetUi();
    UiScript* script = testCreateScript("click A\ndrag S 50 0\nscroll V -2\nkey escape\nframes 3\ndump\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    screen.value = 50.0f;

    // NOTE: 1 update to build a first frame to aim at, click 3, drag 1 + 1 + 8 + 1, scroll 2, key 1, frames 3. Then
    // dump needs no update of its own: it runs in one more, which ends the script.
    ExpectEq(testRunScript(ui, script, &screen), 22);
    ExpectEq(screen.clickCount, 1);
    ExpectEq(screen.escapeCount, 1);
    // NOTE: The press lands on the handle at 50, then the mouse moves 50 px right along the track.
    Expect(screen.value > 60.0f && screen.value < 100.0f);
    Expect(screen.scroll.offset > 0.0f);
    ExpectEq(uiScriptGetExitCode(script), 0);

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
    UiContext* ui = testResetUi();
    UiScript* script = testCreateScript("click Missing\nclick A\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    testRunScript(ui, script, &screen);
    ExpectEq(screen.clickCount, 0);
    ExpectEq(uiScriptGetExitCode(script), 1);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "error line 1: no visible widget \"Missing\"\n"));
    Expect(!testContains(dump, "> line 2"));
    Expect(testEndsWith(dump, "\nend fail\n"));
}

Test(UiScriptNonAscii)
{
    UiContext* ui = testResetUi();
    UiScript* script = testCreateScript("click \"Caf\xC3\xA9 \xE2\x82\xAC\"\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    testRunScript(ui, script, &screen);
    ExpectEq(uiScriptGetExitCode(script), 1);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "> line 1: click \"Caf\xC3\xA9 \xE2\x82\xAC\"\n"));
    Expect(testContains(dump, "error line 1: no visible widget \"Caf\xC3\xA9 \xE2\x82\xAC\"\n"));
}

Test(UiScriptBadLineQuits)
{
    UiContext* ui = testResetUi();
    UiScript* script = testCreateScript("click A\njump B\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    ExpectEq(testRunScript(ui, script, &screen), 0);
    ExpectEq(screen.clickCount, 0);
    ExpectEq(uiScriptGetExitCode(script), 2);
    Str8 dump = uiScriptTakeDump(script);
    Expect(dump.size == 35 && memcmp(dump.data, "error line 2: bad command\nend fail\n", 35) == 0);
}

Test(UiScriptExpectStopsAtFailure)
{
    UiContext* ui = testResetUi();
    UiScript* script = testCreateScript("expect A present\nexpect S value 50\nexpect Missing absent\n"
                                        "expect A flags !hot,!active\nexpect S value 51\nclick A\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    screen.value = 50.0f;
    testRunScript(ui, script, &screen);
    ExpectEq(screen.clickCount, 0);
    ExpectEq(uiScriptGetExitCode(script), 1);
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
    UiContext* ui = testResetUi();
    UiScript* script = testCreateScript("click A\nwait Late present\nexpect Late value 0\nwait Gone present 0.5\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    u32 updateCount = testRunScript(ui, script, &screen);
    // NOTE: 1 + click 3, about 10 waiting for Late, then 30 (0.5 s) waiting for Gone.
    Expect(updateCount >= 1 + 3 + 10 + 30 && updateCount <= 1 + 3 + 12 + 32);
    ExpectEq(uiScriptGetExitCode(script), 1);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "> line 4: wait Gone present 0.5\nfail line 4: expected present, got absent\nend fail\n"));
}

Test(UiScriptRunTimeout)
{
    UiContext* ui = testResetUi();
    UiScript* script = testCreateScript("frames 1000\n", 1.0);
    Require(script);
    TestScriptScreen screen = {0};
    u32 updateCount = testRunScript(ui, script, &screen);
    Expect(updateCount >= 60 && updateCount <= 62);
    ExpectEq(uiScriptGetExitCode(script), 2);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testEndsWith(dump, "error: timeout, the script ran over 1 s\nend fail\n"));
}

Test(UiScriptShot)
{
    UiContext* ui = testResetUi();
    UiScript* script = testCreateScript("shot a.png\nexpect A present\n", 60.0);
    Require(script);
    TestScriptScreen screen = {0};
    testRunScript(ui, script, &screen);
    ExpectEq(screen.shotCount, 1);
    ExpectEq(uiScriptGetExitCode(script), 0);

    ui = testResetUi();
    script = testCreateScript("shot a.png\nexpect A present\n", 60.0);
    Require(script);
    TestScriptScreen empty = {0};
    screen = empty;
    screen.shouldShotFail = 1;
    testRunScript(ui, script, &screen);
    ExpectEq(screen.shotCount, 1);
    ExpectEq(uiScriptGetExitCode(script), 1);
    Str8 dump = uiScriptTakeDump(script);
    Expect(testContains(dump, "error line 1: can't write the shot \"a.png\"\nend fail\n"));
}

// NOTE: The widget a target finds in the last frame, 0 when none.
static const UiWidget* testFindWidget(UiContext* ui, Str8 target)
{
    UiCommand command =
    {
        .target = target,
    };
    return uiScriptFindWidget(ui, &command);
}

static void testRunLocatorFrame(UiContext* ui, SysInput* input, UiScroll* outer, UiScroll* inner)
{
    uiBegin(ui, input, &g_TestDrawList);
    uiBeginScroll(ui, Str8Lit("Outer"), outer, 300, 300, 6.0f);
    uiBeginScroll(ui, Str8Lit("V"), inner, 200, 60, 6.0f);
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
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiScroll outer = {0};
    UiScroll inner = {0};
    testRunLocatorFrame(ui, &input, &outer, &inner);
    // NOTE: Scrolled so the first rows of V are hidden above its top.
    inner.offset = 100.0f;
    testRunLocatorFrame(ui, &input, &outer, &inner);

    const UiWidget* first = testFindWidget(ui, Str8Lit("Row[0]"));
    Require(first);
    Expect(first->flags & UiWidgetFlag_Hidden);
    const UiWidget* row = testFindWidget(ui, Str8Lit("Row"));
    Require(row);
    ExpectEq(row->flags & UiWidgetFlag_Hidden, 0);
    const UiWidget* innerView = testFindWidget(ui, Str8Lit("V"));
    Require(innerView);
    ExpectEq(row->parentId, innerView->id);
    Expect(row != first);

    Expect(testFindWidget(ui, Str8Lit("V/Row")) == row);
    Expect(testFindWidget(ui, Str8Lit("Outer/Row")) == row);
    Expect(testFindWidget(ui, Str8Lit("Outer/V/Row[0]")) == first);
    const UiWidget* fifth = testFindWidget(ui, Str8Lit("Outer/V/Row[4]"));
    Require(fifth);
    ExpectEq(fifth->parentId, innerView->id);
    Expect(fifth != row && fifth != first);
    const UiWidget* top = testFindWidget(ui, Str8Lit("Row[5]"));
    Require(top);
    ExpectEq(top->parentId, 0);
    Expect(testFindWidget(ui, Str8Lit("Row[6]")) == 0);
    Expect(testFindWidget(ui, Str8Lit("V/Outer/Row")) == 0);
    Expect(testFindWidget(ui, Str8Lit("Missing/Row")) == 0);
    Expect(testFindWidget(ui, Str8Lit("V/Row[5]")) == 0);

    UiCommand byId =
    {
        .target = Str8Lit("#id"),
        .targetId = fifth->id,
    };
    Expect(uiScriptFindWidget(ui, &byId) == fifth);
}

Test(UiTextAndLabels)
{
    TextContext* text = testCreateText();
    Require(text);
    UiContext* ui = testResetUi();
    ui->text = text;
    ui->font = g_TestRoboto;
    SysInput input = testMakeUiInput(1.0f);
    TextStyle style =
    {
        .font = g_TestRoboto,
        .size = 20.0f,
        .color = DrawColor(255, 255, 255, 255),
        .shouldWrap = 1,
        .scale = 1.0f,
    };
    f32 oneLineHeight = testMeasure(text, Str8Lit("hello"), &style, 1000.0f).y;
    f32 helloWidth = testMeasure(text, Str8Lit("hello"), &style, 1000.0f).x;

    // NOTE: Height 0 fits the text: two lines when the width wraps it. The record's value is the text's width.
    uiBegin(ui, &input, &g_TestDrawList);
    uiText(ui, Str8Lit("hello hello"), &style, helloWidth + 10.0f, 0);
    uiButton(ui, Str8Lit("Open"), 60);
    uiEnd(ui);
    Require(ui->last->count == 2);
    UiWidget* block = &ui->last->widgets[0];
    ExpectEq(block->type, UiWidgetType_Text);
    ExpectEq(block->rect.h, fCeil(2.0f * oneLineHeight));
    Expect(testIsNear(block->value, helloWidth));

    // NOTE: The button's label is glyphs from the atlas, cut by a clip inside the button.
    u32 labelCommandCount = 0;
    UiRect button = ui->last->widgets[1].rect;
    for (u32 i = 0; i < g_TestDrawList.commandCount; i += 1)
    {
        DrawCommand* command = &g_TestDrawList.commands[i];
        b32 isInButton = command->clip.y0 >= (i32)button.y && command->clip.y1 <= (i32)(button.y + button.h);
        if (command->texture == text->atlas.texture && command->indexCount > 0 && isInButton)
        {
            labelCommandCount += 1;
            Expect(command->clip.x1 <= (i32)(button.x + button.w));
        }
    }
    ExpectEq(labelCommandCount, 1);
}

// Text fields and the clipboard.

static u8 g_TestFieldText[64];

static UiTextBuffer testMakeField(Str8 initial, uptr capacity)
{
    Assert(capacity <= ArrayCount(g_TestFieldText));
    UiTextBuffer text =
    {
        .data = g_TestFieldText,
        .size = initial.size,
        .capacity = capacity,
    };
    memcpy(text.data, initial.data, initial.size);
    return text;
}

static b32 testFieldIs(UiTextBuffer* text, Str8 expected)
{
    Str8 characters = uiFieldGetText(text);
    return str8Equals(characters, expected);
}

// NOTE: One update: the field "F" (300 wide at 12, 12; 100 high when multiline), then a button "B" below it. The
// input's edges are cleared afterwards, the way the platform layer does. Returns what uiTextField returned.
static b32 testRunFieldFrame(UiContext* ui, SysInput* input, UiTextBuffer* text, u32 flags)
{
    f32 height = 0.0f;
    if (flags & UiTextFlag_Multiline)
    {
        height = 100.0f;
    }
    uiBegin(ui, input, &g_TestDrawList);
    b32 hasChanged = uiTextField(ui, Str8Lit("F"), text, flags, 300, height);
    uiButton(ui, Str8Lit("B"), 100);
    uiEnd(ui);
    inpEndUpdate(input);
    return hasChanged;
}

static void testClickField(UiContext* ui, SysInput* input, UiTextBuffer* text, u32 flags, f32 x, f32 y)
{
    input->mouse = MakeVector2(x, y);
    inpSetButton(&input->mouseButtons[MouseButton_Left], 1);
    testRunFieldFrame(ui, input, text, flags);
    inpSetButton(&input->mouseButtons[MouseButton_Left], 0);
    testRunFieldFrame(ui, input, text, flags);
}

// NOTE: Presses key for one update with the modifier held (Key_None for none).
static b32 testPressFieldKey(UiContext* ui, SysInput* input, UiTextBuffer* text, u32 flags, Key modifier, Key key)
{
    if (modifier != Key_None)
    {
        inpSetButton(&input->keys[modifier], 1);
    }
    inpSetButton(&input->keys[key], 1);
    inpSetButton(&input->keys[key], 0);
    b32 hasChanged = testRunFieldFrame(ui, input, text, flags);
    if (modifier != Key_None)
    {
        inpSetButton(&input->keys[modifier], 0);
    }
    return hasChanged;
}

static b32 testTypeIntoField(UiContext* ui, SysInput* input, UiTextBuffer* text, u32 flags, Str8 typed)
{
    Assert(typed.size <= ArrayCount(input->text));
    input->textSize = (u32)typed.size;
    memcpy(input->text, typed.data, typed.size);
    return testRunFieldFrame(ui, input, text, flags);
}

static b32 testClipboardIs(UiContext* ui, Str8 expected)
{
    Str8 clipboard =
    {
        .data = ui->clipboard,
        .size = ui->clipboardSize,
    };
    return str8Equals(clipboard, expected);
}

Test(UiFieldInsertFiltersAndCuts)
{
    UiContext* ui = testResetUi();
    UiFocusedField* field = &ui->field;
    UiTextBuffer text = testMakeField(Str8Lit("ab"), 8);
    field->caret = 1;
    field->anchor = 1;
    // NOTE: A single line drops '\r', '\n' and other control characters.
    Expect(uiFieldInsert(field, &text, Str8Lit("x\r\n\ty"), 0));
    Expect(testFieldIs(&text, Str8Lit("axyb")));
    ExpectEq(field->caret, 3);
    ExpectEq(field->anchor, 3);

    // NOTE: Multiline keeps '\n' and still drops '\r'.
    Expect(uiFieldInsert(field, &text, Str8Lit("\r\n"), 1));
    Expect(testFieldIs(&text, Str8Lit("axy\nb")));

    // NOTE: The selection is replaced, whichever way it was made.
    field->caret = 0;
    field->anchor = 4;
    Expect(uiFieldInsert(field, &text, Str8Lit("Z"), 0));
    Expect(testFieldIs(&text, Str8Lit("Zb")));
    ExpectEq(field->caret, 1);

    // NOTE: From the first character that doesn't fit whole, the rest is dropped.
    text = testMakeField(Str8Lit("abcdef"), 12);
    field->caret = 6;
    field->anchor = 6;
    Expect(uiFieldInsert(field, &text, Str8Lit("\u00E9\u20AC\u20ACz"), 0));
    Expect(!uiFieldInsert(field, &text, Str8Lit("\u00E9"), 0));
    Expect(testFieldIs(&text, Str8Lit("abcdef\u00E9\u20AC")));
    ExpectEq(field->caret, 11);

    // NOTE: Broken UTF-8 after a dropped character doesn't go past the capacity either.
    text = testMakeField(Str8Lit(""), 4);
    text.data[4] = '!';
    field->caret = 0;
    field->anchor = 0;
    Expect(uiFieldInsert(field, &text, Str8Lit("abcd\n\x80\x80"), 0));
    Expect(testFieldIs(&text, Str8Lit("abcd")));
    ExpectEq(field->caret, 4);
    ExpectEq(text.data[4], '!');
}

Test(UiTextFieldFocus)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiTextBuffer text = testMakeField(Str8Lit(""), 32);
    testRunFieldFrame(ui, &input, &text, 0);
    u32 id = ui->last->widgets[0].id;
    ExpectEq(ui->last->widgets[0].type, UiWidgetType_TextField);
    ExpectEq(ui->field.id, 0);

    // NOTE: Typing goes nowhere until a click focuses the field.
    Expect(!testTypeIntoField(ui, &input, &text, 0, Str8Lit("x")));
    Expect(testFieldIs(&text, Str8Lit("")));
    testClickField(ui, &input, &text, 0, 50, 20);
    ExpectEq(ui->field.id, id);
    Expect(ui->last->widgets[0].flags & UiWidgetFlag_Focused);
    Expect(testTypeIntoField(ui, &input, &text, 0, Str8Lit("x")));
    Expect(testFieldIs(&text, Str8Lit("x")));

    // NOTE: A click elsewhere unfocuses, and so does Escape.
    testClickField(ui, &input, &text, 0, 50, 60);
    ExpectEq(ui->field.id, 0);
    Expect(!(ui->last->widgets[0].flags & UiWidgetFlag_Focused));
    testClickField(ui, &input, &text, 0, 50, 20);
    ExpectEq(ui->field.id, id);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Escape);
    ExpectEq(ui->field.id, 0);

    // NOTE: A field that isn't drawn loses the focus.
    testClickField(ui, &input, &text, 0, 50, 20);
    uiBegin(ui, &input, &g_TestDrawList);
    uiEnd(ui);
    ExpectEq(ui->field.id, 0);
}

Test(UiTextFieldEditing)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiTextBuffer text = testMakeField(Str8Lit(""), 32);
    testRunFieldFrame(ui, &input, &text, 0);
    testClickField(ui, &input, &text, 0, 50, 20);

    testTypeIntoField(ui, &input, &text, 0, Str8Lit("h\u00E9llo"));
    Expect(testFieldIs(&text, Str8Lit("h\u00E9llo")));
    ExpectEq(ui->field.caret, 6);
    Expect(testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Backspace));
    Expect(testFieldIs(&text, Str8Lit("h\u00E9ll")));
    // NOTE: Two lefts from the end land after the e-acute, which takes 2 bytes.
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    ExpectEq(ui->field.caret, 3);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Backspace);
    Expect(testFieldIs(&text, Str8Lit("hll")));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Home);
    ExpectEq(ui->field.caret, 0);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Delete);
    Expect(testFieldIs(&text, Str8Lit("ll")));
    // NOTE: Nothing to delete is no change.
    Expect(!testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Backspace));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_End);
    ExpectEq(ui->field.caret, 2);

    // NOTE: Shift extends the selection; Left without shift collapses it to its left end.
    testPressFieldKey(ui, &input, &text, 0, Key_Shift, Key_Left);
    ExpectEq(ui->field.caret, 1);
    ExpectEq(ui->field.anchor, 2);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    ExpectEq(ui->field.caret, 1);
    ExpectEq(ui->field.anchor, 1);

    // NOTE: Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V.
    testPressFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_A);
    ExpectEq(ui->field.anchor, 0);
    ExpectEq(ui->field.caret, 2);
    testPressFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_C);
    Expect(testClipboardIs(ui, Str8Lit("ll")));
    ExpectEq(uiGetCopiedText(ui).size, 2);
    Expect(testFieldIs(&text, Str8Lit("ll")));
    testPressFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_X);
    Expect(testFieldIs(&text, Str8Lit("")));
    ExpectEq(uiGetCopiedText(ui).size, 2);
    testPressFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_V);
    testPressFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, Str8Lit("llll")));
    ExpectEq(uiGetCopiedText(ui).size, 0);

    // NOTE: AltGr is Ctrl+Alt: no shortcut, but its letters type.
    inpSetButton(&input.keys[Key_Alt], 1);
    Expect(!uiWantsPaste(ui, &input));
    testPressFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, Str8Lit("llll")));
    inpSetButton(&input.keys[Key_Ctrl], 1);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("\u20AC"));
    Expect(testFieldIs(&text, Str8Lit("llll\u20AC")));
    inpSetButton(&input.keys[Key_Ctrl], 0);
    inpSetButton(&input.keys[Key_Alt], 0);

    // NOTE: The app asks for the OS clipboard only for a Ctrl+V into a focused field.
    inpSetButton(&input.keys[Key_Ctrl], 1);
    inpSetButton(&input.keys[Key_V], 1);
    Expect(uiWantsPaste(ui, &input));
    inpEndUpdate(&input);
    inpSetButton(&input.keys[Key_V], 0);
    inpSetButton(&input.keys[Key_Ctrl], 0);
    uiSetClipboard(ui, Str8Lit("pasted"));
    Expect(testClipboardIs(ui, Str8Lit("pasted")));
}

Test(UiTextFieldPassword)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiTextBuffer text = testMakeField(Str8Lit(""), 32);
    u32 flags = UiTextFlag_Password;
    testRunFieldFrame(ui, &input, &text, flags);
    testClickField(ui, &input, &text, flags, 50, 20);
    testTypeIntoField(ui, &input, &text, flags, Str8Lit("s\u00E9" "cret"));
    Expect(testFieldIs(&text, Str8Lit("s\u00E9" "cret")));

    // NOTE: Never copied or cut, and recorded as one star per character.
    testPressFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_A);
    testPressFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_C);
    Expect(testClipboardIs(ui, Str8Lit("")));
    ExpectEq(uiGetCopiedText(ui).size, 0);
    testPressFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_X);
    Expect(testFieldIs(&text, Str8Lit("s\u00E9" "cret")));
    Str8 recordedText = ui->last->widgets[0].text;
    Expect(str8Equals(recordedText, Str8Lit("******")));

    // NOTE: Paste works.
    uiSetClipboard(ui, Str8Lit("x"));
    testPressFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, Str8Lit("x")));
}

Test(UiTextFieldMultiline)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiTextBuffer text = testMakeField(Str8Lit(""), 32);
    u32 flags = UiTextFlag_Multiline;
    testRunFieldFrame(ui, &input, &text, flags);
    testClickField(ui, &input, &text, flags, 50, 20);
    testTypeIntoField(ui, &input, &text, flags, Str8Lit("ab"));
    testPressFieldKey(ui, &input, &text, flags, Key_None, Key_Enter);
    testTypeIntoField(ui, &input, &text, flags, Str8Lit("cd"));
    Expect(testFieldIs(&text, Str8Lit("ab\ncd")));

    // NOTE: Home and End are the line's; Up and Down move between lines. Without a font every x is 0, which every
    // character boundary matches, so they land at the line's end (UiTextFieldHitTest checks the x with a font).
    testPressFieldKey(ui, &input, &text, flags, Key_None, Key_Home);
    ExpectEq(ui->field.caret, 3);
    testPressFieldKey(ui, &input, &text, flags, Key_None, Key_Up);
    ExpectEq(ui->field.caret, 2);
    testPressFieldKey(ui, &input, &text, flags, Key_None, Key_Home);
    ExpectEq(ui->field.caret, 0);
    testPressFieldKey(ui, &input, &text, flags, Key_None, Key_Down);
    ExpectEq(ui->field.caret, 5);
    testPressFieldKey(ui, &input, &text, flags, Key_Shift, Key_Up);
    ExpectEq(ui->field.caret, 2);
    ExpectEq(ui->field.anchor, 5);
    testPressFieldKey(ui, &input, &text, flags, Key_None, Key_End);
    testPressFieldKey(ui, &input, &text, flags, Key_None, Key_Down);
    ExpectEq(ui->field.caret, 5);

    uiSetClipboard(ui, Str8Lit("1\r\n2"));
    testPressFieldKey(ui, &input, &text, flags, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, Str8Lit("ab\ncd1\n2")));

    // NOTE: A single-line field ignores Enter and strips pasted newlines.
    text = testMakeField(Str8Lit(""), 32);
    testRunFieldFrame(ui, &input, &text, 0);
    testClickField(ui, &input, &text, 0, 50, 20);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Enter);
    testPressFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, Str8Lit("12")));
}

// NOTE: A context with Roboto for its labels, so text has widths.
static UiContext* testResetUiWithFont(void)
{
    UiContext* ui = testResetUi();
    ui->text = testCreateText();
    ui->font = g_TestRoboto;
    return ui;
}

Test(UiTextFieldHitTest)
{
    UiContext* ui = testResetUiWithFont();
    Require(ui->text);
    SysInput input = testMakeUiInput(1.0f);
    UiTextBuffer text = testMakeField(Str8Lit("hello world"), 32);
    testRunFieldFrame(ui, &input, &text, 0);
    TextStyle style = uiFieldMakeStyle(ui);
    // NOTE: The text starts at the field's x (12) plus a padding of 6.
    f32 left = 18.0f;
    f32 helWidth = testMeasureWidth(ui->text, Str8Lit("hel"), &style);
    f32 hellWidth = testMeasureWidth(ui->text, Str8Lit("hell"), &style);
    Require(hellWidth > helWidth && helWidth > 0.0f);

    // NOTE: A click lands on the nearest character boundary.
    testClickField(ui, &input, &text, 0, left + helWidth + 0.3f * (hellWidth - helWidth), 20);
    ExpectEq(ui->field.caret, 3);
    testClickField(ui, &input, &text, 0, left + helWidth + 0.7f * (hellWidth - helWidth), 20);
    ExpectEq(ui->field.caret, 4);
    testClickField(ui, &input, &text, 0, left - 4.0f + 1.0f, 20);
    ExpectEq(ui->field.caret, 0);
    testClickField(ui, &input, &text, 0, 300, 20);
    ExpectEq(ui->field.caret, 11);

    // NOTE: A drag selects from the press to the mouse.
    input.mouse = MakeVector2(left + 1.0f, 20);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 1);
    testRunFieldFrame(ui, &input, &text, 0);
    input.mouse = MakeVector2(left + helWidth, 20);
    testRunFieldFrame(ui, &input, &text, 0);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 0);
    testRunFieldFrame(ui, &input, &text, 0);
    ExpectEq(ui->field.anchor, 0);
    ExpectEq(ui->field.caret, 3);

    // NOTE: Multiline: the second line is one line height lower; Up keeps the x.
    text = testMakeField(Str8Lit("hello\nhello"), 32);
    u32 flags = UiTextFlag_Multiline;
    testRunFieldFrame(ui, &input, &text, flags);
    f32 lineHeight = uiFieldGetLineHeight(ui);
    f32 top = 12.0f + 6.0f;
    testClickField(ui, &input, &text, flags, left + helWidth + 1.0f, top + 1.5f * lineHeight);
    ExpectEq(ui->field.caret, 9);
    testPressFieldKey(ui, &input, &text, flags, Key_None, Key_Up);
    ExpectEq(ui->field.caret, 3);
}

// NOTE: e acute, the euro sign and an emoji take 2, 3 and 4 bytes of UTF-8. Every check is on whole texts, so it holds
// whatever a caret position counts.
Test(UiTextFieldNonAscii)
{
    UiContext* ui = testResetUiWithFont();
    Require(ui->text);
    SysInput input = testMakeUiInput(1.0f);
    UiTextBuffer text = testMakeField(Str8Lit(""), 32);
    testRunFieldFrame(ui, &input, &text, 0);
    testClickField(ui, &input, &text, 0, 50, 20);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("\u00E9\u20AC\U0001F600"));
    Expect(testFieldIs(&text, Str8Lit("\u00E9\u20AC\U0001F600")));

    // NOTE: Left and Right step over one character of each size.
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("3"));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("2"));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Left);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("1"));
    Expect(testFieldIs(&text, Str8Lit("1\u00E92\u20AC3\U0001F600")));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Right);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("a"));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Right);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Right);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("b"));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Right);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Right);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("c"));
    Expect(testFieldIs(&text, Str8Lit("1\u00E9a2\u20ACb3\U0001F600c")));

    // NOTE: Backspace and Delete take whole characters.
    text = testMakeField(Str8Lit("\u00E9\u20AC\U0001F600"), 32);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_End);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Backspace);
    Expect(testFieldIs(&text, Str8Lit("\u00E9\u20AC")));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Backspace);
    Expect(testFieldIs(&text, Str8Lit("\u00E9")));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Backspace);
    Expect(testFieldIs(&text, Str8Lit("")));
    text = testMakeField(Str8Lit("\u00E9\u20AC\U0001F600"), 32);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Home);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Delete);
    Expect(testFieldIs(&text, Str8Lit("\u20AC\U0001F600")));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Delete);
    Expect(testFieldIs(&text, Str8Lit("\U0001F600")));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Delete);
    Expect(testFieldIs(&text, Str8Lit("")));

    // NOTE: A selection of the two middle characters is copied, cut and pasted whole.
    text = testMakeField(Str8Lit("a\u20AC\U0001F600b"), 32);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Home);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Right);
    testPressFieldKey(ui, &input, &text, 0, Key_Shift, Key_Right);
    testPressFieldKey(ui, &input, &text, 0, Key_Shift, Key_Right);
    testPressFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_X);
    Expect(testClipboardIs(ui, Str8Lit("\u20AC\U0001F600")));
    Expect(testFieldIs(&text, Str8Lit("ab")));
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_End);
    testPressFieldKey(ui, &input, &text, 0, Key_Ctrl, Key_V);
    Expect(testFieldIs(&text, Str8Lit("ab\u20AC\U0001F600")));

    // NOTE: A click lands between characters, on the side of the nearer one.
    text = testMakeField(Str8Lit("\u00E9\u20AC\u00E9"), 32);
    testRunFieldFrame(ui, &input, &text, 0);
    TextStyle style = uiFieldMakeStyle(ui);
    f32 left = 18.0f;
    f32 acuteWidth = testMeasureWidth(ui->text, Str8Lit("\u00E9"), &style);
    f32 acuteEuroWidth = testMeasureWidth(ui->text, Str8Lit("\u00E9\u20AC"), &style);
    testClickField(ui, &input, &text, 0, left + acuteWidth + 0.3f * (acuteEuroWidth - acuteWidth), 20);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("|"));
    Expect(testFieldIs(&text, Str8Lit("\u00E9|\u20AC\u00E9")));
    text = testMakeField(Str8Lit("\u00E9\u20AC\u00E9"), 32);
    testClickField(ui, &input, &text, 0, left + acuteWidth + 0.7f * (acuteEuroWidth - acuteWidth), 20);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("|"));
    Expect(testFieldIs(&text, Str8Lit("\u00E9\u20AC|\u00E9")));

    // NOTE: A password's stars stand for characters: a click at the second star's end is behind the second character.
    text = testMakeField(Str8Lit("\u00E9\u20AC\U0001F600"), 32);
    f32 starWidth = uiFieldGetStarWidth(ui);
    testClickField(ui, &input, &text, UiTextFlag_Password, left + 2.0f * starWidth, 20);
    Str8 recordedText = ui->last->widgets[0].text;
    Expect(str8Equals(recordedText, Str8Lit("***")));
    testTypeIntoField(ui, &input, &text, UiTextFlag_Password, Str8Lit("|"));
    Expect(testFieldIs(&text, Str8Lit("\u00E9\u20AC|\U0001F600")));

    // NOTE: The caller's new text has another character around the caret's byte: the caret moves to its start.
    text = testMakeField(Str8Lit("abcd"), 32);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_End);
    text = testMakeField(Str8Lit("ab\U0001F600"), 32);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("|"));
    Expect(testFieldIs(&text, Str8Lit("ab|\U0001F600")));
}

Test(UiClipboardCut)
{
    UiContext* ui = testResetUi();
    static u8 characters[UI_MAX_CLIPBOARD_SIZE + 1];
    memset(characters, 'a', sizeof(characters));
    Str8 euro = Str8Lit("\u20AC");
    memcpy(characters + UI_MAX_CLIPBOARD_SIZE - 2, euro.data, euro.size);
    Str8 tooLongText =
    {
        .data = characters,
        .size = sizeof(characters),
    };
    uiSetClipboard(ui, tooLongText);
    ExpectEq(ui->clipboardSize, UI_MAX_CLIPBOARD_SIZE - 2);
}

Test(UiTextFieldScrollsToCaret)
{
    UiContext* ui = testResetUiWithFont();
    Require(ui->text);
    SysInput input = testMakeUiInput(1.0f);
    UiTextBuffer text = testMakeField(Str8Lit(""), 64);
    testRunFieldFrame(ui, &input, &text, 0);
    testClickField(ui, &input, &text, 0, 50, 20);
    testTypeIntoField(ui, &input, &text, 0, Str8Lit("a long line that is much wider than the field it is in"));
    TextStyle style = uiFieldMakeStyle(ui);
    f32 width = testMeasureWidth(ui->text, Str8Lit("a long line that is much wider than the field it is in"), &style);
    Require(width > 300.0f);
    // NOTE: The caret at the end stays inside the 288 pixels between the paddings.
    Expect(ui->field.scroll.x > 0.0f);
    Expect(width - ui->field.scroll.x <= 288.0f);
    Expect(width - ui->field.scroll.x > 250.0f);
    testPressFieldKey(ui, &input, &text, 0, Key_None, Key_Home);
    Expect(ui->field.scroll.x == 0.0f);
}

Test(UiScriptFileWithout)
{
    static UiScript script;
    u32 errorLine = 0;
    Require(uiScriptParse(&script, Str8Lit("expect-file-without a.ini \"a=\\nb\"\n"), &errorLine));
    ExpectEq(script.commands[0].type, UiCommandType_ExpectFileWithout);
    Str8 raw = script.commands[0].expected;
    Expect(uiScriptIsTextIn(raw, Str8Lit("a=\nb")));
    Expect(uiScriptIsTextIn(raw, Str8Lit("aa=\nbc")));
    Expect(!uiScriptIsTextIn(raw, Str8Lit("a=b")));
    Expect(!uiScriptIsTextIn(raw, Str8Lit("a=\n")));
    Expect(!uiScriptIsTextIn(raw, Str8Lit("")));
}

Test(UiScriptTextCommands)
{
    static UiScript script;
    u32 errorLine = 0;
    Str8 validSource = Str8Lit("type \"a \\\"b\\\" \\\\ \\n\"\nkey ctrl+a\nkey ctrl+shift+left\nkey backspace\nkey delete\nkey home\n"
                        "key end\nexpect F text \"x\\\"\"\n");
    Require(uiScriptParse(&script, validSource, &errorLine));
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
    Expect(uiScriptUnescapeTyped(script.commands[0].target, input.text, &input.textSize));
    Str8 typed =
    {
        .data = input.text,
        .size = input.textSize,
    };
    Expect(str8Equals(typed, Str8Lit("a \"b\" \\ \n")));

    // NOTE: A key with modifiers presses exactly those keys (F5 shares Ctrl's bit modulo 32).
    SysInput keyInput = {0};
    uiScriptRun(&script, &g_TestUi, &script.commands[1], &keyInput, 0.0);
    ExpectEq(keyInput.keys[Key_A].pressCount, 1);
    Expect(keyInput.keys[Key_Ctrl].isDown);
    ExpectEq(keyInput.keys[Key_F1 + 4].pressCount, 0);

    // NOTE: The text check and the dump use the same escapes.
    UiWidget field =
    {
        .type = UiWidgetType_TextField,
        .label = Str8Lit("F"),
        .text = Str8Lit("x\""),
    };
    Expect(uiScriptIsTextEqual(script.commands[7].expected, field.text));
    Expect(!uiScriptIsTextEqual(script.commands[7].expected, Str8Lit("x")));
    Expect(!uiScriptIsTextEqual(script.commands[7].expected, Str8Lit("x\"y")));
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

Test(UiWindowTabsAndSplit)
{
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiWindow window =
    {
        .width = 520.0f,
        .height = 720.0f,
    };
    b32 isShown = 1;
    u32 selectedIndex = 0;
    f32 fraction = 0.5f;
    UiScroll scroll = {0};
    Str8 tabs[] = {Str8Lit("Stats"), Str8Lit("Memory"), Str8Lit("UI")};
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginWindow(ui, Str8Lit("Window"), &window, &isShown);
    uiTabs(ui, tabs, ArrayCount(tabs), &selectedIndex);
    uiBeginSplit(ui, Str8Lit("Splitter"), &fraction);
    uiBeginScroll(ui, Str8Lit("Tree"), &scroll, 0.0f, 0.0f, 0.0f);
    uiTreeRow(ui, Str8Lit("Root"), Str8Lit("window"), 0, 0, 0);
    uiEndScroll(ui);
    uiBeginSplitBottomPane(ui);
    uiLabelValue(ui, Str8Lit("Children"), Str8Lit("0"));
    uiEndRegion(ui);
    uiEndWindow(ui);
    uiEnd(ui);
    const UiWidget* title = testFindWidget(ui, Str8Lit("Window"));
    const UiWidget* tree = testFindWidget(ui, Str8Lit("Tree"));
    const UiWidget* root = testFindWidget(ui, Str8Lit("Root"));
    const UiWidget* splitter = testFindWidget(ui, Str8Lit("Splitter"));
    Require(title && tree && root && splitter);
    ExpectEq(title->rect.w, iMin(input.windowWidth, 520));
    ExpectEq(root->rect.x, tree->rect.x);
    ExpectEq(root->rect.y, tree->rect.y);
    ExpectEq(root->parentId, tree->id);
    ExpectEq(splitter->rect.y, tree->rect.y + tree->rect.h);
}
