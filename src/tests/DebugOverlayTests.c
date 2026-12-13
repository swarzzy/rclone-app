// Debug overlay (DebugOverlay.c): the embedded font, the F1 toggle and the stats text.

Test(OverlayFont)
{
    b32 loaded = ovlInit();
    Expect(loaded && g_Overlay.font);
    if (loaded && g_Overlay.font)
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
    SysInput in = {0};
    ExpectEq(ovlUpdate(&in, 0.0f), 0);
    inpButton(&in.keys[Key_F1], 1);
    ExpectEq(ovlUpdate(&in, 0.0f), 1);
    inpEndUpdate(&in);
    // NOTE: Holding F1 auto-repeats; the overlay stays shown.
    inpButton(&in.keys[Key_F1], 1);
    ExpectEq(ovlUpdate(&in, 0.0f), 1);
    inpEndUpdate(&in);
    inpButton(&in.keys[Key_F1], 0);
    inpButton(&in.keys[Key_F1], 1);
    ExpectEq(ovlUpdate(&in, 0.0f), 0);
    g_Overlay.ui = 0;
    g_Overlay.shown = 0;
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
    Str32 text = ovlStatsText(&stack, stats, 60.0);
    Str32 expected = utf8ToStr32(&stack, Str8Lit("fps 60   frame 16.7 ms\npermanent 5.9 MB / 6.0 MB\nframe 804 B\n"
        "widgets 105\nvertices 2364   triangles 1180   draw calls 133"));
    Expect(str32Equals(text, expected));
    sysFreePages(stack.memory);
}

Test(OverlayMarks)
{
    MemoryStack stack = {0};
    OvlStackMarks marks = {0};
    // NOTE: One mark per position: a later mark at the same position takes it over.
    ovlAddMark(&marks, "a.c", 0);
    ovlAddMark(&marks, "b.c", 10);
    ovlAddMark(&marks, "c.c", 10);
    ovlAddMark(&marks, "d.c", 40);
    ExpectEq(marks.count, 3);
    Expect(strcmp(marks.marks[1].scope, "c.c") == 0);
    // NOTE: A rewind ends the scopes at or past it.
    ovlRewindMarks(&marks, 10);
    ExpectEq(marks.count, 1);
    ovlRewindMarks(&marks, 0);
    ExpectEq(marks.count, 0);

    // NOTE: The hooks keep one list per stack and never record the overlay's own stacks.
    OverlayState saved = g_Overlay;
    OverlayState empty = {0};
    g_Overlay = empty;
    ovlOnMark(&stack, "app.c", 0);
    ovlOnMark(&g_Overlay.frame, "DebugOverlay.c", 0);
    ovlOnMark(&g_Overlay.permanent, "DebugOverlay.c", 0);
    OvlStackMarks* found = ovlFindMarks(&stack);
    Require(found);
    ExpectEq(found->count, 1);
    Expect(!ovlFindMarks(&g_Overlay.frame));
    Expect(!ovlFindMarks(&g_Overlay.permanent));
    ovlOnRewind(&stack, 0);
    ExpectEq(found->count, 0);
    g_Overlay = saved;
}

Test(OverlayTreemap)
{
    i32 mapCount;
    ExpectEq(ovlMapHeight(384, 8, 52, &mapCount), 180);
    ExpectEq(mapCount, 2);
    ExpectEq(ovlMapHeight(284, 8, 52, &mapCount), 130);
    ExpectEq(mapCount, 2);
    ExpectEq(ovlMapHeight(127, 8, 52, &mapCount), 111);
    ExpectEq(mapCount, 1);
    ExpectEq(ovlMapHeight(67, 8, 52, &mapCount), 0);
    ExpectEq(mapCount, 0);

    // NOTE: Bytes 0..10 have no mark, a.c holds 10..40 and again 41..60 after a one-byte tiny.c, which is too small to
    // draw. b.c holds the rest.
    OvlStackMarks marks = {0};
    ovlAddMark(&marks, "src/a.c", 10);
    ovlAddMark(&marks, "src\\tiny.c", 40);
    ovlAddMark(&marks, "a.c", 41);
    ovlAddMark(&marks, "C:/code/b.c", 60);
    DrawRect bounds =
    {
        .x0 = 10,
        .y0 = 20,
        .x1 = 110,
        .y1 = 80,
    };
    OvlTile tiles[OVL_MAX_MARKS + 1] = {0};
    u32 count = ovlLayout(&marks, 100, bounds, tiles);
    Require(count == 4);
    Expect(strcmp(tiles[0].name, "untracked") == 0);
    ExpectEq(tiles[0].bytes, 10);
    ExpectEq(tiles[0].rect.x0, 10);
    ExpectEq(tiles[0].rect.x1, 20);
    Expect(strcmp(tiles[1].name, "a.c") == 0);
    ExpectEq(tiles[1].bytes, 30);
    ExpectEq(tiles[1].rect.x1, 50);
    ExpectEq(tiles[1].rect.y0, 20);
    ExpectEq(tiles[1].rect.y1, 80);
    Expect(strcmp(tiles[2].name, "a.c") == 0);
    ExpectEq(tiles[2].rect.x0, 51);
    Expect(strcmp(tiles[3].name, "b.c") == 0);
    ExpectEq(tiles[3].bytes, 40);
    ExpectEq(tiles[3].rect.x1, 110);
    // NOTE: Same file, same color.
    ExpectEq(tiles[1].color, tiles[2].color);
    Expect(tiles[1].color != tiles[3].color);

    Vector2 mouse =
    {
        .x = 30,
        .y = 35,
    };
    Expect(ovlHitTile(tiles, count, mouse) == &tiles[1]);
    // NOTE: The one-pixel gap after a tile is not part of it.
    mouse.x = 49;
    Expect(!ovlHitTile(tiles, count, mouse));
    mouse.x = 120;
    Expect(!ovlHitTile(tiles, count, mouse));
}

Test(OverlayStackSlotFreed)
{
    OverlayState saved = g_Overlay;
    OverlayState empty = {0};
    g_Overlay = empty;
    MemoryStack stacks[OVL_MAX_STACKS + 1] = {0};
    // NOTE: Short-lived stacks rewound to empty give their slot back, so more stacks than slots still get one.
    for (u32 i = 0; i < ArrayCount(stacks); i += 1)
    {
        ovlOnMark(&stacks[i], "a.c", 0);
        Expect(ovlFindMarks(&stacks[i]) != 0);
        ovlOnRewind(&stacks[i], 0);
        Expect(!ovlFindMarks(&stacks[i]));
    }
    g_Overlay = saved;
}
