// Input edge counting and WM_CHAR text collection (Input.c).

Test(InputPressAndReleaseInOneUpdate)
{
    ButtonState b = {0};
    inpButton(&b, 1);
    inpButton(&b, 0);
    // NOTE: The bug this guards against: a down/up pair between two updates must not vanish.
    ExpectEq(b.down, 0);
    ExpectEq(b.pressCount, 1);
    ExpectEq(b.releaseCount, 1);
}

Test(InputRepeatAndStrayRelease)
{
    ButtonState b = {0};
    inpButton(&b, 0);
    ExpectEq(b.releaseCount, 0);
    inpButton(&b, 1);
    inpButton(&b, 1);
    inpButton(&b, 1);
    ExpectEq(b.down, 1);
    ExpectEq(b.pressCount, 3);
    ExpectEq(b.releaseCount, 0);
}

Test(InputEndUpdateKeepsHeldState)
{
    SysInput in = {0};
    u16 high = 0;
    inpButton(&in.keys[Key_A], 1);
    inpButton(&in.mouseButtons[MouseButton_Left], 1);
    in.wheel = 2.0f;
    inpChar16(&in, &high, 'x');
    inpEndUpdate(&in);
    ExpectEq(in.keys[Key_A].down, 1);
    ExpectEq(in.keys[Key_A].pressCount, 0);
    ExpectEq(in.mouseButtons[MouseButton_Left].down, 1);
    ExpectEq(in.mouseButtons[MouseButton_Left].pressCount, 0);
    Expect(in.wheel == 0.0f);
    ExpectEq(in.textSize, 0);
}

Test(InputReleaseAll)
{
    SysInput in = {0};
    inpButton(&in.keys[Key_Ctrl], 1);
    inpButton(&in.mouseButtons[MouseButton_Right], 1);
    inpReleaseAll(&in);
    ExpectEq(in.keys[Key_Ctrl].down, 0);
    ExpectEq(in.keys[Key_Ctrl].releaseCount, 1);
    ExpectEq(in.mouseButtons[MouseButton_Right].releaseCount, 1);
    ExpectEq(in.keys[Key_Shift].releaseCount, 0);
}

Test(InputCharUtf8)
{
    SysInput in = {0};
    u16 high = 0;
    inpChar16(&in, &high, 'a');
    inpChar16(&in, &high, 0x00E9); // e acute: 2 bytes
    inpChar16(&in, &high, 0x20AC); // euro sign: 3 bytes
    inpChar16(&in, &high, 0xD83D); // U+1F600 as a UTF-16 pair: 4 bytes
    inpChar16(&in, &high, 0xDE00);
    u8 expected[] = {'a', 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80};
    Require(in.textSize == sizeof(expected));
    for (u32 i = 0; i < sizeof(expected); i += 1)
    {
        ExpectEq(in.text[i], expected[i]);
    }
}

Test(InputCharDropsControlAndBrokenPairs)
{
    SysInput in = {0};
    u16 high = 0;
    inpChar16(&in, &high, '\b');
    inpChar16(&in, &high, '\r');
    inpChar16(&in, &high, 0x7F);
    inpChar16(&in, &high, 0xDE00); // NOTE: Low half alone.
    inpChar16(&in, &high, 0xD83D); // NOTE: High half, then a plain character.
    inpChar16(&in, &high, 'b');
    Require(in.textSize == 1);
    ExpectEq(in.text[0], 'b');
}

Test(InputCharFullBufferDropsWholeChar)
{
    SysInput in = {0};
    u16 high = 0;
    for (u32 i = 0; i < sizeof(in.text) - 1; i += 1)
    {
        inpChar16(&in, &high, 'z');
    }
    inpChar16(&in, &high, 0x00E9); // NOTE: 2 bytes into 1 free byte: dropped.
    ExpectEq(in.textSize, sizeof(in.text) - 1);
    inpChar16(&in, &high, 'z');
    ExpectEq(in.textSize, sizeof(in.text));
}
