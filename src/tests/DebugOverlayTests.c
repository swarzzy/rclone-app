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
    MemoryStack frame = {.used = 804};
    AppStats stats =
    {
        .permanent = &permanent,
        .frame = &frame,
        .ui = ui,
        .list = list,
    };
    Str32 text = ovlStatsText(&stack, stats, 60.0);
    Str32 expected = utf8ToStr32(&stack, Str8Lit("fps 60   frame 16.7 ms\npermanent 5.9 MB / 6.0 MB\nframe 804 B\n"
        "widgets 105\nvertices 2364   triangles 1180   draw calls 133"));
    Expect(str32Equals(text, expected));
    sysFreePages(stack.memory);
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

    MemoryScope records[] =
    {
        {
            .name = "child",
            .start = 5,
            .end = 35,
        },
        {
            .name = "tiny",
            .start = 35,
            .end = 36,
        },
        {
            .name = "outer",
            .start = 0,
            .end = 60,
        },
        {
            .name = "second",
            .start = 60,
            .end = 90,
        },
    };
    MemoryStack stack =
    {
        .scopes = records,
        .scopeCount = ArrayCount(records),
        .used = 100,
    };
    DrawRect bounds =
    {
        .x0 = 10,
        .y0 = 20,
        .x1 = 110,
        .y1 = 80,
    };
    OvlTile tiles[2 * ArrayCount(records) + 1] = {0};
    OvlTile repeat[ArrayCount(tiles)] = {0};
    u32 count = ovlLayout(&stack, bounds, 10, tiles);
    Require(count == 5);
    Expect(strcmp(tiles[0].name, "outer") == 0);
    Expect(strcmp(tiles[1].name, "child") == 0);
    ExpectEq(count, ovlLayout(&stack, bounds, 10, repeat));
    for (u32 i = 0; i < count; i += 1)
    {
        ExpectEq(tiles[i].rect.x0, repeat[i].rect.x0);
        ExpectEq(tiles[i].rect.y0, repeat[i].rect.y0);
        ExpectEq(tiles[i].rect.x1, repeat[i].rect.x1);
        ExpectEq(tiles[i].rect.y1, repeat[i].rect.y1);
        ExpectEq(tiles[i].color, repeat[i].color);
    }
    ExpectEq(tiles[0].rect.x1, 70);
    ExpectEq(tiles[1].rect.y0, 30);
    ExpectEq(tiles[1].rect.x1, 40);
    ExpectEq(tiles[1].rect.y1, 80);
    ExpectEq(tiles[2].bytes, 29);
    ExpectEq(tiles[2].rect.x0, 41);
    ExpectEq(tiles[2].rect.x1, 70);
    Expect(strcmp(tiles[2].name, "other") == 0);
    ExpectEq(tiles[3].rect.x1, 100);
    ExpectEq(tiles[4].bytes, 10);
    Expect(strcmp(tiles[4].name, "untracked") == 0);

    Vector2 mouse =
    {
        .x = 20,
        .y = 35,
    };
    Expect(ovlHitTile(tiles, count, mouse) == &tiles[1]);
    mouse.y = 25;
    Expect(ovlHitTile(tiles, count, mouse) == &tiles[0]);
    mouse.x = 110;
    Expect(!ovlHitTile(tiles, count, mouse));
    mouse.x = 40;
    mouse.y = 35;
    Expect(ovlHitTile(tiles, count, mouse) == &tiles[0]);
    mouse.x = 39;
    Expect(ovlHitTile(tiles, count, mouse) == &tiles[0]);
    mouse.x = 20;
    mouse.y = 79;
    Expect(!ovlHitTile(tiles, count, mouse));

    records[0].start = records[2].start;
    records[0].end = records[2].end;
    records[1] = records[2];
    records[1].name = "middle";
    count = ovlLayout(&stack, bounds, 10, tiles);
    Require(count == 5);
    Expect(strcmp(tiles[0].name, "outer") == 0);
    Expect(strcmp(tiles[1].name, "middle") == 0);
    Expect(strcmp(tiles[2].name, "child") == 0);
    ExpectEq(tiles[2].rect.y0, 40);
    mouse.x = 20;
    mouse.y = 45;
    Expect(ovlHitTile(tiles, count, mouse) == &tiles[2]);
}
