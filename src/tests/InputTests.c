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

Test(InputCharCodepoints)
{
    SysInput in = {0};
    u16 high = 0;
    inpChar16(&in, &high, 'a');
    inpChar16(&in, &high, 0x00E9); // e acute
    inpChar16(&in, &high, 0xD83D); // U+1F600 as a UTF-16 pair
    inpChar16(&in, &high, 0xDE00);
    Require(in.textSize == 3);
    ExpectEq(in.text[0], 'a');
    ExpectEq(in.text[1], 0xE9);
    ExpectEq(in.text[2], 0x1F600);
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

Test(InputCharFullBuffer)
{
    SysInput in = {0};
    u16 high = 0;
    for (u32 i = 0; i < ArrayCount(in.text) + 1; i += 1)
    {
        inpChar16(&in, &high, 'z');
    }
    ExpectEq(in.textSize, ArrayCount(in.text));
}

Test(InputKeyHelpers)
{
    SysInput in = {0};
    Expect(!sysGetKeyDown(&in, Key_F1));
    Expect(!sysGetKeyPressed(&in, Key_F1));
    inpButton(&in.keys[Key_F1], 1);
    Expect(sysGetKeyDown(&in, Key_F1));
    Expect(sysGetKeyPressed(&in, Key_F1));
    ExpectEq(sysGetKeyPressCount(&in, Key_F1), 1);
    inpEndUpdate(&in);
    // NOTE: Auto-repeat counts as a press for text editing, not as a new press.
    inpButton(&in.keys[Key_F1], 1);
    inpButton(&in.keys[Key_F1], 1);
    Expect(sysGetKeyDown(&in, Key_F1));
    Expect(!sysGetKeyPressed(&in, Key_F1));
    ExpectEq(sysGetKeyPressCount(&in, Key_F1), 2);
    inpEndUpdate(&in);
    // NOTE: Released and pressed again between two updates.
    inpButton(&in.keys[Key_F1], 0);
    inpButton(&in.keys[Key_F1], 1);
    Expect(sysGetKeyPressed(&in, Key_F1));
}
