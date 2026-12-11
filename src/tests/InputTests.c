// Input edge counting and WM_CHAR text collection (Input.c).

Test(InputPressAndReleaseInOneUpdate)
{
    ButtonState b = {0};
    inputButton(&b, 1);
    inputButton(&b, 0);
    // NOTE: The bug this guards against: a down/up pair between two updates must not vanish.
    ExpectEq(b.down, 0);
    ExpectEq(b.pressCount, 1);
    ExpectEq(b.releaseCount, 1);
}

Test(InputRepeatAndStrayRelease)
{
    ButtonState b = {0};
    inputButton(&b, 0);
    ExpectEq(b.releaseCount, 0);
    inputButton(&b, 1);
    inputButton(&b, 1);
    inputButton(&b, 1);
    ExpectEq(b.down, 1);
    ExpectEq(b.pressCount, 3);
    ExpectEq(b.releaseCount, 0);
}

Test(InputEndUpdateKeepsHeldState)
{
    PlatformInput in = {0};
    inputButton(&in.keys[Key_A], 1);
    inputButton(&in.mouseButtons[MouseButton_Left], 1);
    in.wheel = 2.0f;
    inputChar16(&in, 'x');
    inputEndUpdate(&in);
    ExpectEq(in.keys[Key_A].down, 1);
    ExpectEq(in.keys[Key_A].pressCount, 0);
    ExpectEq(in.mouseButtons[MouseButton_Left].down, 1);
    ExpectEq(in.mouseButtons[MouseButton_Left].pressCount, 0);
    Expect(in.wheel == 0.0f);
    ExpectEq(in.textSize, 0);
}

Test(InputReleaseAll)
{
    PlatformInput in = {0};
    inputButton(&in.keys[Key_Ctrl], 1);
    inputButton(&in.mouseButtons[MouseButton_Right], 1);
    inputChar16(&in, 0xD83D);
    inputReleaseAll(&in);
    ExpectEq(in.highSurrogate, 0);
    ExpectEq(in.keys[Key_Ctrl].down, 0);
    ExpectEq(in.keys[Key_Ctrl].releaseCount, 1);
    ExpectEq(in.mouseButtons[MouseButton_Right].releaseCount, 1);
    ExpectEq(in.keys[Key_Shift].releaseCount, 0);
}

Test(InputCharUtf8)
{
    PlatformInput in = {0};
    inputChar16(&in, 'a');
    inputChar16(&in, 0x00E9); // e acute: 2 bytes
    inputChar16(&in, 0x20AC); // euro sign: 3 bytes
    inputChar16(&in, 0xD83D); // U+1F600 as a UTF-16 pair: 4 bytes
    inputChar16(&in, 0xDE00);
    u8 expected[] = {'a', 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80};
    Require(in.textSize == sizeof(expected));
    for (u32 i = 0; i < sizeof(expected); i += 1)
    {
        ExpectEq(in.text[i], expected[i]);
    }
}

Test(InputCharDropsControlAndBrokenPairs)
{
    PlatformInput in = {0};
    inputChar16(&in, '\b');
    inputChar16(&in, '\r');
    inputChar16(&in, 0x7F);
    inputChar16(&in, 0xDE00); // NOTE: Low half alone.
    inputChar16(&in, 0xD83D); // NOTE: High half, then a plain character.
    inputChar16(&in, 'b');
    Require(in.textSize == 1);
    ExpectEq(in.text[0], 'b');
}

Test(InputCharFullBufferDropsWholeChar)
{
    PlatformInput in = {0};
    for (u32 i = 0; i < sizeof(in.text) - 1; i += 1)
    {
        inputChar16(&in, 'z');
    }
    inputChar16(&in, 0x00E9); // NOTE: 2 bytes into 1 free byte: dropped.
    ExpectEq(in.textSize, sizeof(in.text) - 1);
    inputChar16(&in, 'z');
    ExpectEq(in.textSize, sizeof(in.text));
}
