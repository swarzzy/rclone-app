// Debug overlay (DebugOverlay.c): the embedded font, the F1 toggle and the stats text.

Test(OverlayFont)
{
    b32 isLoaded = ovlInit();
    Expect(isLoaded && g_Overlay.font);
    if (isLoaded && g_Overlay.font)
    {
        ExpectEq(g_Overlay.font->info.numGlyphs, '~' - ' ' + 2);
        for (u32 codepoint = ' '; codepoint <= '~'; codepoint += 1)
        {
            Expect(stbtt_FindGlyphIndex(&g_Overlay.font->info, codepoint) != 0);
        }
        ExpectEq(stbtt_FindGlyphIndex(&g_Overlay.font->info, 0xA1), 0);
    }
    sysFreePages(g_Overlay.frame.memory);
    sysFreePages(g_Overlay.permanent.memory);
    OverlayState empty = {0};
    g_Overlay = empty;
}

Test(OverlayF1Toggles)
{
    MemoryStack stack = mmStackReserve(Megabytes(16));
    g_Overlay.ui = uiCreate(&stack, 0, 0);
    Require(g_Overlay.ui);
    SysInput input = {0};
    ExpectEq(ovlUpdate(&input, 0.0f), 0);
    inpSetButton(&input.keys[Key_F1], 1);
    ExpectEq(ovlUpdate(&input, 0.0f), 1);
    inpEndUpdate(&input);
    // NOTE: Holding F1 auto-repeats; the overlay stays shown.
    inpSetButton(&input.keys[Key_F1], 1);
    ExpectEq(ovlUpdate(&input, 0.0f), 1);
    inpEndUpdate(&input);
    inpSetButton(&input.keys[Key_F1], 0);
    inpSetButton(&input.keys[Key_F1], 1);
    ExpectEq(ovlUpdate(&input, 0.0f), 0);
    g_Overlay.ui = 0;
    g_Overlay.isShown = 0;
    sysFreePages(stack.memory);
}

Test(OverlayStatsText)
{
    MemoryStack stack = mmStackReserve(Megabytes(16));
    UiContext* ui = uiCreate(&stack, 0, 0);
    Require(ui);
    ui->last = &ui->frames[0];
    ui->last->count = 105;
    MemoryStack permanent =
    {
        .used = Megabytes(5) + Kilobytes(900),
        .committed = Megabytes(6),
    };
    DrawList* list = mmStackPush(&stack, sizeof(DrawList));
    Require(list);
    list->vertexCount = 2364;
    list->indexCount = 3540;
    list->commandCount = 133;
    OvlAppStats stats =
    {
        .permanent = &permanent,
        .frameUsed = 804,
        .ui = ui,
        .list = list,
    };
    UiContext* panel = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    g_Overlay.frame = stack;
    uiBegin(panel, &input, &g_TestDrawList);
    ovlDrawStats(panel, stats, 60.0);
    uiEnd(panel);
    const UiWidget* fps = testFindWidget(panel, Str32Lit("FPS"));
    const UiWidget* frameTime = testFindWidget(panel, Str32Lit("Frame time"));
    const UiWidget* widgets = testFindWidget(panel, Str32Lit("Widgets"));
    const UiWidget* frame = uidbgFindWidget(panel, uiHash(Str32Lit("Frame used / committed"), 0));
    u32 transfersWidgetId = uiHash(Str32Lit("Transfers used / committed"), 0);
    Require(fps && frameTime && widgets && frame);
    Expect(!uidbgFindWidget(panel, transfersWidgetId));
    Expect(str32Equals(fps->text, Str32Lit("60")));
    Expect(str32Equals(frameTime->text, Str32Lit("16.7 ms")));
    Expect(str32Equals(widgets->text, Str32Lit("105")));
    Expect(str32Equals(frame->text, Str32Lit("804 B / 0 B")));

    MemoryStack transferStack =
    {
        .used = Megabytes(1),
        .committed = Megabytes(2),
    };
    stats.transferStack = &transferStack;
    uiBegin(panel, &input, &g_TestDrawList);
    ovlDrawStats(panel, stats, 60.0);
    uiEnd(panel);

    const UiWidget* transfersWidget = uidbgFindWidget(panel, transfersWidgetId);
    Require(transfersWidget);
    Expect(str32Equals(transfersWidget->text, Str32Lit("1.0 MB / 2.0 MB")));

    MemoryStack empty = {0};
    g_Overlay.frame = empty;
    sysFreePages(stack.memory);
}

Test(OverlayMarks)
{
    MemoryStack stack = {0};
    OvlStackMarks marks = {0};
    // NOTE: One mark per position: a later mark at the same position takes it over.
    ovlRecordStackMark(&marks, "a.c", 0, 0);
    ovlRecordStackMark(&marks, "b.c", 0, 10);
    ovlRecordStackMark(&marks, "c.c", 0, 10);
    ovlRecordStackMark(&marks, "d.c", 0, 40);
    ExpectEq(marks.count, 3);
    Expect(strcmp(marks.marks[1].subsystem, "c.c") == 0);
    // NOTE: A rewind ends the scopes at or past it.
    ovlDiscardRewoundStackMarks(&marks, 10);
    ExpectEq(marks.count, 1);
    ovlDiscardRewoundStackMarks(&marks, 0);
    ExpectEq(marks.count, 0);

    // NOTE: The hooks keep one list per stack and never record the overlay's own stacks.
    OverlayState savedOverlay = g_Overlay;
    OverlayState empty = {0};
    g_Overlay = empty;
    ovlTrackMemoryStackMark(&stack, "app.c", 0, 0);
    ovlTrackMemoryStackMark(&g_Overlay.frame, "DebugOverlay.c", 0, 0);
    ovlTrackMemoryStackMark(&g_Overlay.permanent, "DebugOverlay.c", 0, 0);
    OvlStackMarks* trackedMarks = ovlFindTrackedStack(&stack);
    Require(trackedMarks);
    ExpectEq(trackedMarks->count, 1);
    Expect(!ovlFindTrackedStack(&g_Overlay.frame));
    Expect(!ovlFindTrackedStack(&g_Overlay.permanent));
    ovlTrackMemoryStackRewind(&stack, 0);
    ExpectEq(trackedMarks->count, 0);
    g_Overlay = savedOverlay;
}

Test(OverlayTreemap)
{
    OvlStackMarks marks = {0};
    ovlRecordStackMark(&marks, "Text", "font atlas", 10);
    ovlRecordStackMark(&marks, "UI", "context", 30);
    ovlRecordStackMark(&marks, "Text", 0, 50);
    ovlRecordStackMark(&marks, "Text", "font atlas", 70);
    ovlRecordStackMark(&marks, "Tiny", 0, 99);
    ovlRecordStackMark(&marks, "UI", "unused", 100);
    DrawRect bounds =
    {
        .x0 = 10,
        .y0 = 20,
        .x1 = 110,
        .y1 = 120,
    };
    OvlTile tiles[OVL_MAX_MARKS + 1] = {0};
    u32 count = ovlLayoutSubsystems(&marks, 100, bounds, tiles);
    Require(count == 3);
    Expect(strcmp(tiles[0].name, "untracked") == 0);
    ExpectEq(tiles[0].bytes, 10);
    ExpectEq(tiles[0].rect.x1, 20);
    Expect(strcmp(tiles[1].name, "Text") == 0);
    ExpectEq(tiles[1].bytes, 69);
    ExpectEq(tiles[1].rect.x1, 89);
    Expect(strcmp(tiles[2].name, "UI") == 0);
    ExpectEq(tiles[2].bytes, 20);
    ExpectEq(tiles[2].rect.x1, 109);

    OvlTile children[OVL_MAX_MARKS] = {0};
    DrawRect body = ovlGetTileFillRect(&tiles[1]);
    body.y0 += 20;
    u32 childCount = ovlLayoutScopes(&marks, 100, &tiles[1], body, children);
    Require(childCount == 2);
    Expect(strcmp(children[0].name, "font atlas") == 0);
    ExpectEq(children[0].bytes, 49);
    Expect(strcmp(children[1].name, "uncategorized") == 0);
    ExpectEq(children[1].bytes, 20);
    Vector2 mouse =
    {
        .x = 30,
        .y = 45,
    };
    Expect(ovlFindTileAt(children, childCount, mouse) == &children[0]);
    mouse.x = 88;
    Expect(!ovlFindTileAt(tiles, count, mouse));
}

Test(OverlayTileLabelsFit)
{
    UiContext* ui = testResetUi();
    ui->text = testCreateText();
    Require(ui->text);
    SysInput input = testMakeUiInput(1.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    TextStyle style = testMakeTextStyle();
    DrawRect tile =
    {
        .x1 = 25,
        .y1 = 5,
    };
    Str32 label = Str32Lit("MMMM");
    ovlDrawLabel(ui, &g_TestDrawList, &style, tile, label);
    ExpectEq(g_TestDrawList.vertexCount, 0);
    tile.x1 = 5;
    tile.y1 = 30;
    ovlDrawLabel(ui, &g_TestDrawList, &style, tile, label);
    ExpectEq(g_TestDrawList.vertexCount, 0);
    tile.x1 = 25;
    ovlDrawLabel(ui, &g_TestDrawList, &style, tile, label);
    ExpectEq(g_TestDrawList.vertexCount, 4);
    DrawRect clip = g_TestDrawList.commands[g_TestDrawList.commandCount - 1].clip;
    ExpectEq(clip.x1, tile.x1);
    ExpectEq(clip.y1, tile.y1);
    uiEnd(ui);
}

Test(OverlayTreeRowFits)
{
    UiContext* ui = testResetUi();
    ui->text = testCreateText();
    Require(ui->text);
    ui->font = g_TestRoboto;
    SysInput input = testMakeUiInput(1.0f);
    uiBegin(ui, &input, &g_TestDrawList);
    uiTreeRow(ui, Str32Lit("Multiline"), Str32Lit("M\nMMMM"), 0, 0, 0);
    ExpectEq(g_TestDrawList.vertexCount, 4);
    u32 firstRowVertexCount = g_TestDrawList.vertexCount;
    uiBeginRegion(ui, 40.0f, 60.0f, 0.0f);
    uiTreeRow(ui, Str32Lit("Wide"), Str32Lit("MMMM"), 0, 0, 0);
    ExpectEq(g_TestDrawList.vertexCount - firstRowVertexCount, 4);
    uiEndRegion(ui);
    uiEnd(ui);
}

Test(OverlayWindowButtonIcons)
{
    testLoadSprites(512, 512, Str8Lit(""));
    UiContext* ui = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    UiWindow window =
    {
        .width = 400.0f,
        .height = 300.0f,
    };
    b32 isShown = 1;
    uiBegin(ui, &input, &g_TestDrawList);
    uiBeginWindow(ui, Str32Lit("Overlay"), &window, &isShown);
    u32 iconCommandCount = 0;
    for (u32 index = 0; index < g_TestDrawList.commandCount; index += 1)
    {
        const DrawCommand* command = &g_TestDrawList.commands[index];
        if (command->texture == g_UiAtlas.atlas.texture && command->shader == DrawShader_DistanceField)
        {
            ExpectEq(command->indexCount, 6);
            iconCommandCount += 1;
        }
    }
    ExpectEq(iconCommandCount, 2);
    uiEndWindow(ui);
    uiEnd(ui);
}

Test(OverlayStackSlotFreed)
{
    OverlayState savedOverlay = g_Overlay;
    OverlayState empty = {0};
    g_Overlay = empty;
    u8 overlayMemory[64] = {0};
    g_Overlay.permanent = mmStackCreate(overlayMemory, sizeof(overlayMemory));
    u8* scratchMemory = mmStackPush(&g_Overlay.permanent, 32);
    MemoryStack overlayScratch = mmStackCreate(scratchMemory, 32);
    ovlTrackMemoryStackMark(&overlayScratch, "Text", "glyph scratch", 0);
    Expect(!ovlFindTrackedStack(&overlayScratch));

    MemoryStack stacks[OVL_MAX_STACKS + 1] = {0};
    // NOTE: Short-lived stacks rewound to empty give their slot back, so more stacks than slots still get one.
    for (u32 i = 0; i < ArrayCount(stacks); i += 1)
    {
        ovlTrackMemoryStackMark(&stacks[i], "a.c", 0, 0);
        Expect(ovlFindTrackedStack(&stacks[i]) != 0);
        ovlTrackMemoryStackRewind(&stacks[i], 0);
        Expect(!ovlFindTrackedStack(&stacks[i]));
    }
    g_Overlay = savedOverlay;
}

Test(OverlayWindowScript)
{
    UiContext* appUi = testResetUi();
    SysInput input = testMakeUiInput(1.0f);
    input.windowWidth = 1280;
    input.windowHeight = 720;
    UiScroll filesScroll = {0};
    uiBegin(appUi, &input, &g_TestDrawList);
    uiBeginScroll(appUi, Str32Lit("Files"), &filesScroll, 0.0f, 0.0f, 6.0f);
    uiButton(appUi, Str32Lit("Open"), 0.0f);
    uiEndScroll(appUi);
    uiEnd(appUi);

    Require(ovlInit());
    MemoryStack permanent = {0};
    permanent.used = Megabytes(4);
    permanent.committed = Megabytes(4);
    MemoryStack frame = {0};
    frame.used = Kilobytes(4);
    frame.committed = Kilobytes(64);
    ovlTrackMemoryStackMark(&permanent, "Text", "atlas", 0);

    MemoryStack transferStack =
    {
        .used = Megabytes(2),
        .committed = Megabytes(3),
    };
    ovlTrackMemoryStackMark(&transferStack, "Transfer", "transfers", 0);
    ovlTrackMemoryStackMark(&transferStack, "Transfer", "picked files", Kilobytes(512));

    ovlRecordAppStats(&permanent, &frame, &transferStack, appUi, &g_TestDrawList);
    UiContext* overlay = ovlOpenForUiScript();
    UiScript* script = testCreateScript(
        "expect Stats value 1\nexpect \"Improved SDF edges\" value 1\nclick \"Improved SDF edges\"\n"
        "wait \"Improved SDF edges\" value 0\nclick Maximize\nwait \"Debug overlay\" value 1\n"
        "click Maximize\nwait \"Debug overlay\" value 0\n"
        "drag Resize -48 -42\ndrag \"Title bar\" 90 0\n"
        "click Memory\nwait Memory value 1\n"
        "click \"Stack picker\"\nwait \"Stack picker\" flags open\nclick Frame\nwait \"Stack picker\" value 1\n"
        "click \"Stack picker\"\nclick Transfers\nwait \"Stack picker\" value 2\n"
        "click Treemap\nwait Size text \"1.5 MB\"\n"
        "click \"Stack picker\"\nclick Permanent\nwait \"Stack picker\" value 0\nclick Treemap\nwait Size present\n"
        "click UI\nwait UI value 1\nclick \"Tree/Root/Expand\"\nwait Root flags !open\n"
        "wait \"Tree/Files\" absent\nclick \"Tree/Root/Expand\"\nwait \"Tree/Files\" present\n"
        "click \"Tree/Files\"\nwait \"Tree/Files\" value 1\nexpect Children text \"2\"\n"
        "drag \"Hierarchy splitter\" 0 64\n"
        "click Close\nwait \"Debug overlay\" absent\nkey f1\nwait \"Debug overlay\" present\nexpect UI value 1\n",
        5.0);
    Require(script);
    for (u32 update = 0; update < 300 && uiScriptGetExitCode(script) < 0; update += 1)
    {
        SysInput scriptedInput = input;
        uiScriptStep(script, overlay, &scriptedInput, (f64)update / 120.0);
        ovlUpdate(&scriptedInput, 0.0f);
        ovlBuild();
        const UiWidget* treemap = testFindWidget(overlay, Str32Lit("Treemap"));
        const UiWidget* resizeGrip = testFindWidget(overlay, Str32Lit("Resize"));
        if (treemap && resizeGrip)
        {
            Expect(treemap->rect.y + treemap->rect.h <= resizeGrip->rect.y);
        }
    }
    ExpectEq(uiScriptGetExitCode(script), 0);
    if (uiScriptGetExitCode(script) != 0)
    {
        Str8 dump = uiScriptTakeDump(script);
        printf("%.*s", (i32)dump.size, (const char*)dump.data);
    }
    ExpectEq(g_TestHasImprovedDistanceFields, 0);
    g_TestHasImprovedDistanceFields = 1;
    ExpectEq(g_Overlay.window.x, 90);
    ExpectEq(g_Overlay.window.width, 472);
    ExpectEq(g_Overlay.window.height, 678);
    Expect(g_Overlay.splitFraction > 0.52f);

    ovlTrackMemoryStackRewind(&permanent, 0);
    ovlTrackMemoryStackRewind(&transferStack, 0);
    sysFreePages(g_Overlay.frame.memory);
    sysFreePages(g_Overlay.permanent.memory);
    OverlayState empty = {0};
    g_Overlay = empty;
}

static void testDrawTexturesTab(UiContext* panel)
{
    SysInput input = testMakeUiInput(1.0f);
    uiBegin(panel, &input, &g_TestDrawList);
    ovlDrawTextures(panel);
    uiEnd(panel);
}

Test(OverlayTextures)
{
    OverlayState savedOverlay = g_Overlay;
    OverlayState empty = {0};
    g_Overlay = empty;
    g_Overlay.frame = mmStackReserve(Megabytes(1));
    g_Overlay.textureSplitFraction = OVL_TEXTURE_LIST_FRACTION;
    u32 atlas = rCreateTexture("font atlas", 0, 2048, 2048, RenderFormat_R8);
    u32 icon = rCreateTexture("folder.png", 0, 16, 16, RenderFormat_Rgba8);
    Require(atlas != RENDER_WHITE_TEXTURE && icon != RENDER_WHITE_TEXTURE);

    UiContext* panel = testResetUi();
    testDrawTexturesTab(panel);
    const UiWidget* header = testFindWidget(panel, Str32Lit("TEXTURES"));
    Require(header);
    Expect(str32Equals(header->text, Str32Lit("3 live   4.0 MB in 69 blocks")));
    Expect(testFindWidget(panel, Str32Lit("Texture list/white")) != 0);
    Expect(testFindWidget(panel, Str32Lit("Texture list/folder.png")) != 0);
    Expect(!testFindWidget(panel, Str32Lit("Size")));

    g_Overlay.selectedTexture = atlas;
    g_Overlay.isTextureSelected = 1;
    testDrawTexturesTab(panel);
    const UiWidget* row = testFindWidget(panel, Str32Lit("Texture list/font atlas"));
    const UiWidget* size = testFindWidget(panel, Str32Lit("Size"));
    const UiWidget* format = testFindWidget(panel, Str32Lit("Format"));
    const UiWidget* blocks = testFindWidget(panel, Str32Lit("Blocks"));
    Require(row && size && format && blocks);
    Expect(row->value == 1.0f);
    Expect(str32Equals(size->text, Str32Lit("2048 x 2048")));
    Expect(str32Equals(format->text, Str32Lit("R8")));
    Expect(str32Equals(blocks->text, Str32Lit("67")));
    const UiWidget* allocated = testFindWidget(panel, Str32Lit("Allocated"));
    Require(allocated);
    Expect(str32Equals(allocated->text, Str32Lit("4.2 MB")));
    u32 previewCommandCount = 0;
    for (u32 index = 0; index < g_TestDrawList.commandCount; index += 1)
    {
        if (g_TestDrawList.commands[index].texture == atlas && g_TestDrawList.commands[index].indexCount == 6)
        {
            previewCommandCount += 1;
        }
    }
    ExpectEq(previewCommandCount, 1);

    rDestroyTexture(atlas);
    testDrawTexturesTab(panel);
    Expect(!testFindWidget(panel, Str32Lit("Texture list/font atlas")));
    Expect(!testFindWidget(panel, Str32Lit("Size")));
    Expect(testFindWidget(panel, Str32Lit("Texture was destroyed")) != 0);
    header = testFindWidget(panel, Str32Lit("TEXTURES"));
    Require(header);
    Expect(str32Equals(header->text, Str32Lit("2 live   1.0 KB in 2 blocks")));

    rDestroyTexture(icon);
    sysFreePages(g_Overlay.frame.memory);
    g_Overlay = savedOverlay;
}
