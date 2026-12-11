#include "Platform.h"

void inputButton(ButtonState* button, b32 down)
{
    if (down)
    {
        button->pressCount += 1;
    }
    else if (button->down)
    {
        // NOTE: An up without a down (the key went down before we had focus) is not a release.
        button->releaseCount += 1;
    }
    button->down = down;
}

void inputReleaseAll(PlatformInput* input)
{
    for (u32 i = 0; i < ArrayCount(input->keys); i += 1)
    {
        inputButton(&input->keys[i], 0);
    }
    for (u32 i = 0; i < ArrayCount(input->mouseButtons); i += 1)
    {
        inputButton(&input->mouseButtons[i], 0);
    }
    input->highSurrogate = 0;
}

void inputChar16(PlatformInput* input, u32 c)
{
    if (c >= 0xD800 && c <= 0xDBFF)
    {
        input->highSurrogate = (u16)c;
        return;
    }

    u32 codepoint = c;
    if (c >= 0xDC00 && c <= 0xDFFF)
    {
        if (!input->highSurrogate)
        {
            return; // NOTE: A low half without a high half is garbage; drop it.
        }
        codepoint = 0x10000 + (((u32)input->highSurrogate - 0xD800) << 10) + (c - 0xDC00);
    }
    // NOTE: A high half followed by anything but a low half is dropped too.
    input->highSurrogate = 0;

    if (codepoint < 0x20 || codepoint == 0x7F)
    {
        return;
    }

    u8 bytes[4];
    u32 size = 0;
    if (codepoint < 0x80)
    {
        bytes[size++] = (u8)codepoint;
    }
    else if (codepoint < 0x800)
    {
        bytes[size++] = (u8)(0xC0 | (codepoint >> 6));
        bytes[size++] = (u8)(0x80 | (codepoint & 0x3F));
    }
    else if (codepoint < 0x10000)
    {
        bytes[size++] = (u8)(0xE0 | (codepoint >> 12));
        bytes[size++] = (u8)(0x80 | ((codepoint >> 6) & 0x3F));
        bytes[size++] = (u8)(0x80 | (codepoint & 0x3F));
    }
    else
    {
        bytes[size++] = (u8)(0xF0 | (codepoint >> 18));
        bytes[size++] = (u8)(0x80 | ((codepoint >> 12) & 0x3F));
        bytes[size++] = (u8)(0x80 | ((codepoint >> 6) & 0x3F));
        bytes[size++] = (u8)(0x80 | (codepoint & 0x3F));
    }

    // NOTE: A full buffer drops the whole character, never half of it.
    if (input->textSize + size > sizeof(input->text))
    {
        return;
    }
    for (u32 i = 0; i < size; i += 1)
    {
        input->text[input->textSize++] = bytes[i];
    }
}

void inputEndUpdate(PlatformInput* input)
{
    for (u32 i = 0; i < ArrayCount(input->keys); i += 1)
    {
        input->keys[i].pressCount = 0;
        input->keys[i].releaseCount = 0;
    }
    for (u32 i = 0; i < ArrayCount(input->mouseButtons); i += 1)
    {
        input->mouseButtons[i].pressCount = 0;
        input->mouseButtons[i].releaseCount = 0;
    }
    input->wheel = 0.0f;
    input->wheelX = 0.0f;
    input->textSize = 0;
}
