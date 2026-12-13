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
    MemoryStack permanent = {.used = Megabytes(5) + Kilobytes(900), .committed = Megabytes(6)};
    DrawList* list = mmStackPush(&stack, sizeof(DrawList));
    Require(list);
    list->vertexCount = 2364;
    list->indexCount = 3540;
    list->commandCount = 133;
    AppStats stats = {.permanent = &permanent, .frameUsedBeforeRewind = 804, .ui = ui, .list = list};
    Str32 text = ovlStatsText(&stack, stats, 60.0);
    Str32 expected = utf8ToStr32(&stack, Str8Lit("fps 60   frame 16.7 ms\npermanent 5.9 MB / 6.0 MB\nframe 804 B\n"
        "widgets 105\nvertices 2364   triangles 1180   draw calls 133"));
    Expect(str32Equals(text, expected));
    sysFreePages(stack.memory);
}
