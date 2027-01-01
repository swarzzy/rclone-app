#include "Input.h"
#include "Utf8.h"

#include <string.h>

void inpSetButton(ButtonState* button, b32 isDown)
{
    if (isDown)
    {
        button->pressCount += 1;
        if (button->isDown)
        {
            button->repeatCount += 1;
        }
    }
    else if (button->isDown)
    {
        // NOTE: An up without a down (the key went down before we had focus) is not a release.
        button->releaseCount += 1;
    }
    button->isDown = isDown;
}

void inpReleaseAll(SysInput* input)
{
    for (u32 i = 0; i < ArrayCount(input->keys); i += 1)
    {
        inpSetButton(&input->keys[i], 0);
    }
    for (u32 i = 0; i < ArrayCount(input->mouseButtons); i += 1)
    {
        inpSetButton(&input->mouseButtons[i], 0);
    }
}

void inpAddChar16(SysInput* input, u16* pendingHigh, u32 unit)
{
    if (unit >= 0xD800 && unit <= 0xDBFF)
    {
        *pendingHigh = (u16)unit;
        return;
    }

    u32 codepoint = unit;
    if (unit >= 0xDC00 && unit <= 0xDFFF)
    {
        if (!*pendingHigh)
        {
            return; // NOTE: A low half without a high half is garbage; drop it.
        }
        codepoint = 0x10000 + (((u32)*pendingHigh - 0xD800) << 10) + (unit - 0xDC00);
    }
    // NOTE: A high half followed by anything but a low half is dropped too.
    *pendingHigh = 0;

    if (codepoint < 0x20 || codepoint == 0x7F)
    {
        return;
    }

    u8 bytes[UTF8_MAX_BYTES];
    u32 size = utf8Encode(codepoint, bytes);
    if (size > ArrayCount(input->text) - input->textSize)
    {
        return;
    }
    memcpy(input->text + input->textSize, bytes, size);
    input->textSize += size;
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
    return input->keys[key].isDown;
}

b32 sysGetKeyPressed(const SysInput* input, Key key)
{
    return input->keys[key].pressCount > input->keys[key].repeatCount;
}

u32 sysGetKeyPressCount(const SysInput* input, Key key)
{
    return input->keys[key].pressCount;
}
