// Input edge counting and WM_CHAR text collection (Input.c).

Test(InputPressAndReleaseInOneUpdate)
{
    ButtonState button = {0};
    inpSetButton(&button, 1);
    inpSetButton(&button, 0);
    // NOTE: The bug this guards against: a down/up pair between two updates must not vanish.
    ExpectEq(button.isDown, 0);
    ExpectEq(button.pressCount, 1);
    ExpectEq(button.releaseCount, 1);
}

Test(InputRepeatAndStrayRelease)
{
    ButtonState button = {0};
    inpSetButton(&button, 0);
    ExpectEq(button.releaseCount, 0);
    inpSetButton(&button, 1);
    inpSetButton(&button, 1);
    inpSetButton(&button, 1);
    ExpectEq(button.isDown, 1);
    ExpectEq(button.pressCount, 3);
    ExpectEq(button.releaseCount, 0);
}

Test(InputEndUpdateKeepsHeldState)
{
    SysInput input = {0};
    u16 highSurrogate = 0;
    inpSetButton(&input.keys[Key_A], 1);
    inpSetButton(&input.mouseButtons[MouseButton_Left], 1);
    input.wheel = 2.0f;
    inpAddChar16(&input, &highSurrogate, 'x');
    inpEndUpdate(&input);
    ExpectEq(input.keys[Key_A].isDown, 1);
    ExpectEq(input.keys[Key_A].pressCount, 0);
    ExpectEq(input.mouseButtons[MouseButton_Left].isDown, 1);
    ExpectEq(input.mouseButtons[MouseButton_Left].pressCount, 0);
    Expect(input.wheel == 0.0f);
    ExpectEq(input.textSize, 0);
}

Test(InputReleaseAll)
{
    SysInput input = {0};
    inpSetButton(&input.keys[Key_Ctrl], 1);
    inpSetButton(&input.mouseButtons[MouseButton_Right], 1);
    inpReleaseAll(&input);
    ExpectEq(input.keys[Key_Ctrl].isDown, 0);
    ExpectEq(input.keys[Key_Ctrl].releaseCount, 1);
    ExpectEq(input.mouseButtons[MouseButton_Right].releaseCount, 1);
    ExpectEq(input.keys[Key_Shift].releaseCount, 0);
}

Test(InputCharCodepoints)
{
    SysInput input = {0};
    u16 highSurrogate = 0;
    inpAddChar16(&input, &highSurrogate, 'a');
    inpAddChar16(&input, &highSurrogate, 0x00E9); // e acute
    inpAddChar16(&input, &highSurrogate, 0xD83D); // U+1F600 as a UTF-16 pair
    inpAddChar16(&input, &highSurrogate, 0xDE00);
    Str8 typed =
    {
        .data = input.text,
        .size = input.textSize,
    };
    Expect(str8Equals(typed, Str8Lit("a\u00E9\U0001F600")));
}

Test(InputCharDropsControlAndBrokenPairs)
{
    SysInput input = {0};
    u16 highSurrogate = 0;
    inpAddChar16(&input, &highSurrogate, '\b');
    inpAddChar16(&input, &highSurrogate, '\r');
    inpAddChar16(&input, &highSurrogate, 0x7F);
    inpAddChar16(&input, &highSurrogate, 0xDE00); // NOTE: Low half alone.
    inpAddChar16(&input, &highSurrogate, 0xD83D); // NOTE: High half, then a plain character.
    inpAddChar16(&input, &highSurrogate, 'b');
    Require(input.textSize == 1);
    ExpectEq(input.text[0], 'b');
}

Test(InputCharFullBuffer)
{
    SysInput input = {0};
    u16 highSurrogate = 0;
    for (u32 i = 0; i < ArrayCount(input.text) + 1; i += 1)
    {
        inpAddChar16(&input, &highSurrogate, 'z');
    }
    ExpectEq(input.textSize, ArrayCount(input.text));

    // NOTE: A character that fits only in part is dropped.
    input.textSize = ArrayCount(input.text) - 1;
    inpAddChar16(&input, &highSurrogate, 0x00E9);
    ExpectEq(input.textSize, ArrayCount(input.text) - 1);
}

Test(InputKeyHelpers)
{
    SysInput input = {0};
    Expect(!sysGetKeyDown(&input, Key_F1));
    Expect(!sysGetKeyPressed(&input, Key_F1));
    inpSetButton(&input.keys[Key_F1], 1);
    Expect(sysGetKeyDown(&input, Key_F1));
    Expect(sysGetKeyPressed(&input, Key_F1));
    ExpectEq(sysGetKeyPressCount(&input, Key_F1), 1);
    inpEndUpdate(&input);
    // NOTE: Auto-repeat counts as a press for text editing, not as a new press.
    inpSetButton(&input.keys[Key_F1], 1);
    inpSetButton(&input.keys[Key_F1], 1);
    Expect(sysGetKeyDown(&input, Key_F1));
    Expect(!sysGetKeyPressed(&input, Key_F1));
    ExpectEq(sysGetKeyPressCount(&input, Key_F1), 2);
    inpEndUpdate(&input);
    // NOTE: Released and pressed again between two updates.
    inpSetButton(&input.keys[Key_F1], 0);
    inpSetButton(&input.keys[Key_F1], 1);
    Expect(sysGetKeyPressed(&input, Key_F1));
}
