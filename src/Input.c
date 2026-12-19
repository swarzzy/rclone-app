#include "Input.h"

void inpButton(ButtonState* button, b32 down)
{
    if (down)
    {
        button->pressCount += 1;
        if (button->down)
        {
            button->repeatCount += 1;
        }
    }
    else if (button->down)
    {
        // NOTE: An up without a down (the key went down before we had focus) is not a release.
        button->releaseCount += 1;
    }
    button->down = down;
}

void inpReleaseAll(SysInput* input)
{
    for (u32 i = 0; i < ArrayCount(input->keys); i += 1)
    {
        inpButton(&input->keys[i], 0);
    }
    for (u32 i = 0; i < ArrayCount(input->mouseButtons); i += 1)
    {
        inpButton(&input->mouseButtons[i], 0);
    }
}

void inpChar16(SysInput* input, u16* pendingHigh, u32 c)
{
    if (c >= 0xD800 && c <= 0xDBFF)
    {
        *pendingHigh = (u16)c;
        return;
    }

    u32 codepoint = c;
    if (c >= 0xDC00 && c <= 0xDFFF)
    {
        if (!*pendingHigh)
        {
            return; // NOTE: A low half without a high half is garbage; drop it.
        }
        codepoint = 0x10000 + (((u32)*pendingHigh - 0xD800) << 10) + (c - 0xDC00);
    }
    // NOTE: A high half followed by anything but a low half is dropped too.
    *pendingHigh = 0;

    if (codepoint < 0x20 || codepoint == 0x7F)
    {
        return;
    }

    if (input->textSize == ArrayCount(input->text))
    {
        return;
    }
    input->text[input->textSize] = codepoint;
    input->textSize += 1;
}

void inpEndUpdate(SysInput* input)
{
    for (u32 i = 0; i < ArrayCount(input->keys); i += 1)
    {
        input->keys[i].pressCount = 0;
        input->keys[i].repeatCount = 0;
        input->keys[i].releaseCount = 0;
    }
    for (u32 i = 0; i < ArrayCount(input->mouseButtons); i += 1)
    {
        input->mouseButtons[i].pressCount = 0;
        input->mouseButtons[i].repeatCount = 0;
        input->mouseButtons[i].releaseCount = 0;
    }
    input->wheel = 0.0f;
    input->wheelX = 0.0f;
    input->textSize = 0;
}

b32 sysGetKeyDown(const SysInput* input, Key key)
{
    return input->keys[key].down;
}

b32 sysGetKeyPressed(const SysInput* input, Key key)
{
    return input->keys[key].pressCount > input->keys[key].repeatCount;
}

u32 sysGetKeyPressCount(const SysInput* input, Key key)
{
    return input->keys[key].pressCount;
}
