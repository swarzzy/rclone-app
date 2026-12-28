#define MM_SCOPE_NAME "UI"

#include "UiScript.h"
#include "UiInternal.h"
#include "Input.h" // NOTE: The script fills input the way the platform layer does.
#include "Strings.h"
#include "Utf8.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma warning(push, 0)
#endif
#include <stb/stb_sprintf.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma warning(pop)
#endif

#define UI_SCRIPT_MAX_COMMANDS 1024
#define UI_SCRIPT_DUMP_BYTES Megabytes(1)
#define UI_SCRIPT_DRAG_STEPS 8
#define UI_SCRIPT_WAIT_TIMEOUT 5.0f
#define UI_SCRIPT_MAX_FRAME_COUNT 100000.0f

typedef enum UiCommandType
{
    UiCommandType_Click,
    UiCommandType_Drag,
    UiCommandType_Scroll,
    UiCommandType_Key,
    UiCommandType_Type,
    UiCommandType_Frames,
    UiCommandType_Dump,
    UiCommandType_Expect,
    UiCommandType_Wait,
    UiCommandType_Shot,
    UiCommandType_ExpectFile,
    UiCommandType_ExpectFileWithout,
    UiCommandType_LoseDevice,
    UiCommandType_Dialog,
    UiCommandType_Drop,
    UiCommandType_Count
} UiCommandType;

// NOTE: What expect and wait test.
typedef enum UiCheck
{
    UiCheck_Present,
    UiCheck_Absent,
    UiCheck_Value,
    UiCheck_Flags,
    UiCheck_Text,
    UiCheck_Count
} UiCheck;

typedef struct UiCommand
{
    UiCommandType type;
    u32 line;
    Str32 text; // NOTE: The whole line, for the trace. Strings point into the script text, decoded to UTF-32.
    Str32 target; // NOTE: A label path, #id, shot's file, or type's text as written (escapes not undone).
    u32 targetId; // NOTE: Set for a #id target, 0 for a label.
    f32 x; // NOTE: drag dx, scroll notches, expected value.
    f32 y;
    Key key;
    u32 modifiers; // NOTE: Bit 1 << key for each modifier key held with key, or with a click.
    u32 count;
    UiCheck check;
    Str32 field; // NOTE: The check's field and value as written, for the failure message.
    Str32 expected;
    u32 flagsSet; // NOTE: A flags check passes when these are set and flagsClear are clear.
    u32 flagsClear;
    f32 timeoutSeconds; // NOTE: wait, seconds.
} UiCommand;

struct UiScript
{
    UiCommand commands[UI_SCRIPT_MAX_COMMANDS];
    u32 commandCount;
    u32 commandIndex;
    u32 step; // NOTE: Updates the current command has run.
    f64 timeoutSeconds;
    f64 startSeconds; // NOTE: Clock at the first step, -1 before it.
    f64 commandStartSeconds; // NOTE: Clock at the current command's first step, for wait.
    i32 exitCode; // NOTE: -1 while running.
    Vector2 mouse;
    Vector2 dragStep;
    ButtonState left;
    f32 wheel;
    b32 isFileCheckPending;
    Str32 shotPath; // NOTE: Set by shot until the caller takes it.
    b32 isShotPending; // NOTE: Set by shot until the caller says it's written.
    b32 shouldLoseDevice; // NOTE: Set by lose-device until the caller takes it; the command waits until then.
    b32 hasDialogAnswer; // NOTE: Set by dialog until the caller takes dialogAnswer.
    Str32 dialogAnswer; // NOTE: As written in the script, escapes not undone.
    b32 hasDrop; // NOTE: Set by drop until the caller takes droppedPaths.
    Str32 droppedPaths; // NOTE: As written in the script, escapes not undone.
    b32 hasDumpChanged; // NOTE: Set by every print, cleared by uiScriptTakeDump.
    u8 dump[UI_SCRIPT_DUMP_BYTES];
    uptr dumpSize;
};

static const char* g_UiFlagNames[] = {"hot", "active", "open", "hidden", "focused"};

_Static_assert(Key_Alt < 32, "modifiers are bits of a u32");

static b32 uiScriptIsSpace(u32 character)
{
    return character == ' ' || character == '\t' || character == '\r';
}

// NOTE: a equals b, an ASCII name from the code.
static b32 uiStrEquals(Str32 a, const char* b)
{
    uptr size = strlen(b);
    if (a.size != size)
    {
        return 0;
    }
    for (uptr i = 0; i < size; i += 1)
    {
        if (a.data[i] != (u8)b[i])
        {
            return 0;
        }
    }
    return 1;
}

// NOTE: Splits off the next token of line: a "quoted" string or a run of non-spaces. Returns 0 at the end of the line.
// Sets *unclosed for a quoted string the line ends inside.
static b32 uiScriptTakeToken(Str32* line, Str32* token, b32* isUnclosed)
{
    while (line->size > 0 && uiScriptIsSpace(line->data[0]))
    {
        line->data += 1;
        line->size -= 1;
    }
    if (line->size == 0)
    {
        return 0;
    }

    uptr endIndex = 0;
    if (line->data[0] == '"')
    {
        endIndex = 1;
        while (endIndex < line->size && line->data[endIndex] != '"')
        {
            if (line->data[endIndex] == '\\' && endIndex + 1 < line->size)
            {
                endIndex += 1; // NOTE: An escape: \" doesn't end the string.
            }
            endIndex += 1;
        }
        token->data = line->data + 1;
        token->size = endIndex - 1;
        if (endIndex < line->size)
        {
            endIndex += 1; // NOTE: Past the closing quote.
        }
        else
        {
            *isUnclosed = 1;
        }
    }
    else
    {
        while (endIndex < line->size && !uiScriptIsSpace(line->data[endIndex]))
        {
            endIndex += 1;
        }
        token->data = line->data;
        token->size = endIndex;
    }

    line->data += endIndex;
    line->size -= endIndex;
    return 1;
}

static b32 uiScriptParseNumber(Str32 token, f32* value)
{
    char buffer[64];
    if (token.size == 0 || token.size >= sizeof(buffer))
    {
        return 0;
    }
    for (uptr i = 0; i < token.size; i += 1)
    {
        if (token.data[i] > 127)
        {
            return 0;
        }
        buffer[i] = (char)token.data[i];
    }
    buffer[token.size] = 0;
    char* end = 0;
    *value = strtof(buffer, &end);
    return end == buffer + token.size;
}

static Key uiScriptFindKey(Str32 name)
{
    static const struct { const char* name; Key key; } keys[] =
    {
        {"f1", Key_F1}, {"escape", Key_Escape}, {"enter", Key_Enter}, {"tab", Key_Tab}, {"space", Key_Space},
        {"up", Key_Up}, {"down", Key_Down}, {"left", Key_Left}, {"right", Key_Right}, {"home", Key_Home},
        {"end", Key_End}, {"backspace", Key_Backspace}, {"delete", Key_Delete},
    };
    for (u32 i = 0; i < ArrayCount(keys); i += 1)
    {
        if (uiStrEquals(name, keys[i].name))
        {
            return keys[i].key;
        }
    }
    if (name.size == 1 && name.data[0] >= 'a' && name.data[0] <= 'z')
    {
        return Key_A + (Key)(name.data[0] - 'a');
    }
    return Key_None;
}

static Key uiScriptGetModifierKey(Str32 name)
{
    if (uiStrEquals(name, "ctrl"))
    {
        return Key_Ctrl;
    }
    if (uiStrEquals(name, "shift"))
    {
        return Key_Shift;
    }
    if (uiStrEquals(name, "alt"))
    {
        return Key_Alt;
    }
    return Key_None;
}

// NOTE: A click's modifiers joined with +: "ctrl+shift".
static b32 uiScriptParseModifiers(Str32 token, UiCommand* command)
{
    while (token.size)
    {
        uptr plusIndex = 0;
        while (plusIndex < token.size && token.data[plusIndex] != '+')
        {
            plusIndex += 1;
        }
        Str32 name =
        {
            .data = token.data,
            .size = plusIndex,
        };
        Key modifier = uiScriptGetModifierKey(name);
        if (modifier == Key_None)
        {
            return 0;
        }
        command->modifiers |= 1u << modifier;
        uptr usedLength = plusIndex < token.size ? plusIndex + 1 : plusIndex;
        token.data += usedLength;
        token.size -= usedLength;
    }
    return command->modifiers != 0;
}

// NOTE: A key name, after modifiers joined to it with +: "ctrl+shift+left".
static b32 uiScriptParseKey(Str32 token, UiCommand* command)
{
    for (;;)
    {
        uptr plusIndex = 0;
        while (plusIndex < token.size && token.data[plusIndex] != '+')
        {
            plusIndex += 1;
        }
        if (plusIndex == token.size)
        {
            break;
        }
        Str32 name =
        {
            .data = token.data,
            .size = plusIndex,
        };
        Key modifier = uiScriptGetModifierKey(name);
        if (modifier == Key_None)
        {
            return 0;
        }
        command->modifiers |= 1u << modifier;
        token.data += plusIndex + 1;
        token.size -= plusIndex + 1;
    }
    command->key = uiScriptFindKey(token);
    return command->key != Key_None;
}

static void uiScriptHoldModifiers(UiCommand* command, SysInput* input)
{
    // NOTE: input is the caller's per-update copy, so the keys are up again in the next update's copy.
    static const Key modifiers[] = {Key_Shift, Key_Ctrl, Key_Alt};
    for (u32 i = 0; i < ArrayCount(modifiers); i += 1)
    {
        if (command->modifiers & (1u << modifiers[i]))
        {
            inpSetButton(&input->keys[modifiers[i]], 1);
        }
    }
}

// NOTE: Takes the next character of a quoted string as written in a script: \n is a newline, a \ before anything else
// is that character (\" and \\).
static u32 uiScriptTakeChar(Str32* raw)
{
    u32 character = raw->data[0];
    uptr usedLength = 1;
    if (character == '\\' && raw->size > 1)
    {
        character = raw->data[1];
        if (character == 'n')
        {
            character = '\n';
        }
        usedLength = 2;
    }
    raw->data += usedLength;
    raw->size -= usedLength;
    return character;
}

// NOTE: raw, a quoted string as written in a script, unescaped equals text.
static b32 uiScriptIsTextEqual(Str32 raw, Str32 text)
{
    for (uptr i = 0; i < text.size; i += 1)
    {
        if (raw.size == 0)
        {
            return 0;
        }
        u32 character = uiScriptTakeChar(&raw);
        if (character != text.data[i])
        {
            return 0;
        }
    }
    return raw.size == 0;
}

// NOTE: raw, a quoted string as written in a script, unescaped is somewhere in text.
static b32 uiScriptIsTextIn(Str32 raw, Str32 text)
{
    for (uptr start = 0; start <= text.size; start += 1)
    {
        Str32 rest = raw;
        uptr at = start;
        while (rest.size && at < text.size)
        {
            u32 character = uiScriptTakeChar(&rest);
            if (character != text.data[at])
            {
                break;
            }
            at += 1;
            if (!rest.size)
            {
                return 1;
            }
        }
    }
    return !raw.size;
}

// NOTE: Unescapes type's text into the input's typed text. Returns 0 when it doesn't fit SYS_INPUT_TEXT_CHARS.
static b32 uiScriptUnescapeTyped(Str32 raw, u32 out[SYS_INPUT_TEXT_CHARS], u32* count)
{
    *count = 0;
    while (raw.size > 0)
    {
        if (*count == SYS_INPUT_TEXT_CHARS)
        {
            return 0;
        }
        out[*count] = uiScriptTakeChar(&raw);
        *count += 1;
    }
    return 1;
}

// NOTE: A label path, or #id with 8 hex digits.
static b32 uiScriptParseTarget(Str32 token, UiCommand* command)
{
    command->target = token;
    if (token.size != 9 || token.data[0] != '#')
    {
        return 1;
    }
    u32 id = 0;
    for (uptr i = 1; i < token.size; i += 1)
    {
        i32 digit = str32GetHexDigitValue(token.data[i]);
        if (digit < 0)
        {
            return 0;
        }
        id = id * 16 + (u32)digit;
    }
    command->targetId = id;
    return 1;
}

// NOTE: A comma list of flag names, each with an optional ! for "must be clear".
static b32 uiScriptParseFlags(Str32 list, UiCommand* command)
{
    while (list.size > 0)
    {
        uptr end = 0;
        while (end < list.size && list.data[end] != ',')
        {
            end += 1;
        }
        Str32 name =
        {
            .data = list.data,
            .size = end,
        };
        b32 mustBeClear = name.size > 0 && name.data[0] == '!';
        if (mustBeClear)
        {
            name.data += 1;
            name.size -= 1;
        }
        u32 flag = 0;
        for (u32 bit = 0; bit < ArrayCount(g_UiFlagNames); bit += 1)
        {
            if (uiStrEquals(name, g_UiFlagNames[bit]))
            {
                flag = 1u << bit;
            }
        }
        if (!flag)
        {
            return 0;
        }
        if (mustBeClear)
        {
            command->flagsClear |= flag;
        }
        else
        {
            command->flagsSet |= flag;
        }
        uptr skip = end;
        if (end < list.size)
        {
            skip += 1; // NOTE: The comma.
        }
        list.data += skip;
        list.size -= skip;
    }
    return 1;
}

// NOTE: expect <target> <field> [value], wait <target> <field> [value] [timeout]. present and absent take no value.
static b32 uiScriptParseCheck(Str32* args, u32 argCount, UiCommand* command)
{
    b32 isTargetValid = uiScriptParseTarget(args[0], command);
    if (!isTargetValid)
    {
        return 0;
    }

    command->field = args[1];
    command->timeoutSeconds = UI_SCRIPT_WAIT_TIMEOUT;
    u32 requiredArgCount = 2;
    if (uiStrEquals(args[1], "present"))
    {
        command->check = UiCheck_Present;
    }
    else if (uiStrEquals(args[1], "absent"))
    {
        command->check = UiCheck_Absent;
    }
    else if (uiStrEquals(args[1], "value"))
    {
        command->check = UiCheck_Value;
        requiredArgCount = 3;
    }
    else if (uiStrEquals(args[1], "flags"))
    {
        command->check = UiCheck_Flags;
        requiredArgCount = 3;
    }
    else if (uiStrEquals(args[1], "text"))
    {
        command->check = UiCheck_Text;
        requiredArgCount = 3;
    }
    else
    {
        return 0;
    }
    if (argCount < requiredArgCount)
    {
        return 0;
    }
    if (requiredArgCount == 3)
    {
        command->expected = args[2];
        b32 isExpectedValid = 0;
        if (command->check == UiCheck_Value)
        {
            isExpectedValid = uiScriptParseNumber(args[2], &command->x);
        }
        else if (command->check == UiCheck_Text)
        {
            isExpectedValid = 1;
        }
        else
        {
            isExpectedValid = uiScriptParseFlags(args[2], command);
        }
        if (!isExpectedValid)
        {
            return 0;
        }
    }

    if (argCount == requiredArgCount)
    {
        return 1;
    }
    if (command->type != UiCommandType_Wait || argCount != requiredArgCount + 1)
    {
        return 0;
    }
    return uiScriptParseNumber(args[requiredArgCount], &command->timeoutSeconds) && command->timeoutSeconds >= 0.0f;
}

static b32 uiScriptParseLine(Str32 line, UiCommand* command)
{
    // NOTE: The trace shows the line without its trailing spaces or \r.
    command->text = line;
    while (command->text.size > 0 && uiScriptIsSpace(command->text.data[command->text.size - 1]))
    {
        command->text.size -= 1;
    }

    Str32 name = {0};
    Str32 args[4] = {0};
    u32 argCount = 0;
    b32 isUnclosed = 0;
    uiScriptTakeToken(&line, &name, &isUnclosed);
    b32 hasArg = uiScriptTakeToken(&line, &args[0], &isUnclosed);
    while (hasArg)
    {
        argCount += 1;
        hasArg = argCount < ArrayCount(args) && uiScriptTakeToken(&line, &args[argCount], &isUnclosed);
    }

    Str32 rest = {0};
    b32 hasExtraToken = uiScriptTakeToken(&line, &rest, &isUnclosed);
    if (hasExtraToken || isUnclosed)
    {
        return 0;
    }

    static const struct { const char* name; UiCommandType type; u32 minArgs; u32 maxArgs; } commands[] =
    {
        {.name = "click", .type = UiCommandType_Click, .minArgs = 1, .maxArgs = 2},
        {.name = "drag", .type = UiCommandType_Drag, .minArgs = 3, .maxArgs = 3},
        {.name = "scroll", .type = UiCommandType_Scroll, .minArgs = 2, .maxArgs = 2},
        {.name = "key", .type = UiCommandType_Key, .minArgs = 1, .maxArgs = 1},
        {.name = "type", .type = UiCommandType_Type, .minArgs = 1, .maxArgs = 1},
        {.name = "frames", .type = UiCommandType_Frames, .minArgs = 1, .maxArgs = 1},
        {.name = "dump", .type = UiCommandType_Dump, .minArgs = 0, .maxArgs = 0},
        {.name = "expect", .type = UiCommandType_Expect, .minArgs = 2, .maxArgs = 3},
        {.name = "wait", .type = UiCommandType_Wait, .minArgs = 2, .maxArgs = 4},
        {.name = "expect-file", .type = UiCommandType_ExpectFile, .minArgs = 2, .maxArgs = 2},
        {.name = "expect-file-without", .type = UiCommandType_ExpectFileWithout, .minArgs = 2, .maxArgs = 2},
        {.name = "shot", .type = UiCommandType_Shot, .minArgs = 1, .maxArgs = 1},
        {.name = "lose-device", .type = UiCommandType_LoseDevice, .minArgs = 0, .maxArgs = 0},
        {.name = "dialog", .type = UiCommandType_Dialog, .minArgs = 1, .maxArgs = 1},
        {.name = "drop", .type = UiCommandType_Drop, .minArgs = 1, .maxArgs = 1},
    };
    for (u32 i = 0; i < ArrayCount(commands); i += 1)
    {
        if (!uiStrEquals(name, commands[i].name))
        {
            continue;
        }
        if (argCount < commands[i].minArgs || argCount > commands[i].maxArgs)
        {
            return 0;
        }
        command->type = commands[i].type;
        switch (command->type)
        {
            case UiCommandType_Click:
            {
                return uiScriptParseTarget(args[0], command) && (argCount == 1 || uiScriptParseModifiers(args[1], command));
            }
            case UiCommandType_Drag:
            {
                b32 isTargetValid = uiScriptParseTarget(args[0], command);
                return isTargetValid && uiScriptParseNumber(args[1], &command->x) && uiScriptParseNumber(args[2], &command->y);
            }
            case UiCommandType_Scroll:
            {
                return uiScriptParseTarget(args[0], command) && uiScriptParseNumber(args[1], &command->x);
            }
            case UiCommandType_Key:
            {
                return uiScriptParseKey(args[0], command);
            }
            case UiCommandType_Type:
            {
                // NOTE: The whole text arrives in one update, so it must fit the input's typed text.
                command->target = args[0];
                u32 typed[SYS_INPUT_TEXT_CHARS];
                u32 count = 0;
                return uiScriptUnescapeTyped(args[0], typed, &count);
            }
            case UiCommandType_Frames:
            {
                f32 count = 0.0f;
                b32 isNumber = uiScriptParseNumber(args[0], &count);
                if (!isNumber || count < 0.0f || count > UI_SCRIPT_MAX_FRAME_COUNT)
                {
                    return 0;
                }
                command->count = (u32)count;
                return 1;
            }
            case UiCommandType_Expect:
            case UiCommandType_Wait:
            {
                return uiScriptParseCheck(args, argCount, command);
            }
            case UiCommandType_ExpectFile:
            case UiCommandType_ExpectFileWithout:
            {
                command->target = args[0];
                command->expected = args[1];
                return command->target.size != 0;
            }
            case UiCommandType_Shot:
            case UiCommandType_Dialog:
            case UiCommandType_Drop:
            {
                command->target = args[0];
                return 1;
            }
            default:
            {
                return 1;
            }
        }
    }
    return 0;
}

static b32 uiScriptParse(UiScript* script, Str32 text, u32* errorLine)
{
    script->commandCount = 0;
    script->commandIndex = 0;
    script->step = 0;
    script->mouse = MakeVector2(-1.0f, -1.0f);
    u32 lineNumber = 0;
    while (text.size > 0)
    {
        uptr end = 0;
        while (end < text.size && text.data[end] != '\n')
        {
            end += 1;
        }
        Str32 line =
        {
            .data = text.data,
            .size = end,
        };
        uptr skip = end;
        if (end < text.size)
        {
            skip += 1; // NOTE: The newline.
        }
        text.data += skip;
        text.size -= skip;
        lineNumber += 1;

        // NOTE: Skip blank lines and comments. A # later in the line is an #id target, not a comment.
        while (line.size > 0 && uiScriptIsSpace(line.data[0]))
        {
            line.data += 1;
            line.size -= 1;
        }
        if (line.size == 0 || line.data[0] == '#')
        {
            continue;
        }
        if (script->commandCount == UI_SCRIPT_MAX_COMMANDS)
        {
            *errorLine = lineNumber;
            return 0;
        }

        UiCommand* command = &script->commands[script->commandCount];
        UiCommand emptyCommand = {0};
        *command = emptyCommand;
        command->line = lineNumber;
        b32 isLineValid = uiScriptParseLine(line, command);
        if (!isLineValid)
        {
            *errorLine = lineNumber;
            return 0;
        }
        script->commandCount += 1;
    }
    return 1;
}

static void uiScriptPrint(UiScript* script, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    uptr remainingSize = UI_SCRIPT_DUMP_BYTES - script->dumpSize;
    char* end = (char*)script->dump + script->dumpSize;
    i32 writtenSize = stbsp_vsnprintf(end, (i32)remainingSize, format, args);
    va_end(args);

    // NOTE: A full buffer keeps what fit; a line cut short is the sign.
    if (writtenSize > 0)
    {
        uptr size = (uptr)writtenSize;
        if (size >= remainingSize)
        {
            size = remainingSize - 1;
        }
        script->dumpSize += size;
    }
    script->hasDumpChanged = 1;
}

// NOTE: Ends the run: the last dump line says how, and the caller exits with the code.
static void uiScriptEnd(UiScript* script, i32 exitCode)
{
    if (exitCode == 0)
    {
        uiScriptPrint(script, "end pass\n");
    }
    else
    {
        uiScriptPrint(script, "end fail\n");
    }
    script->exitCode = exitCode;
}

// NOTE: Writes flags as the dump does: a comma list, or "-" for none.
static void uiScriptFormatFlags(u32 flags, char* text, i32 textSize)
{
    stbsp_snprintf(text, textSize, "-");
    i32 size = 0;
    for (u32 bit = 0; bit < ArrayCount(g_UiFlagNames); bit += 1)
    {
        if (flags & (1u << bit))
        {
            const char* separator = size > 0 ? "," : "";
            size += stbsp_snprintf(text + size, textSize - size, "%s%s", separator, g_UiFlagNames[bit]);
        }
    }
}

// NOTE: One UTF-32 character into the dump, as UTF-8.
static void uiScriptPrintChar(UiScript* script, u32 character)
{
    u8 bytes[UTF8_MAX_BYTES];
    u32 size = utf8Encode(character, bytes);
    uiScriptPrint(script, "%.*s", (int)size, (const char*)bytes);
}

static void uiScriptPrintStr32(UiScript* script, Str32 text)
{
    for (uptr i = 0; i < text.size; i += 1)
    {
        uiScriptPrintChar(script, text.data[i]);
    }
}

static void uiScriptDumpWidget(UiScript* script, const UiWidget* widget)
{
    char flags[64];
    uiScriptFormatFlags(widget->flags, flags, sizeof(flags));

    const char* typeName = uidbgGetWidgetTypeName(widget->type);
    uiScriptPrint(script, "%08x %08x %s \"", widget->id, widget->parentId, typeName);

    // NOTE: A label is cut at its first newline, so each widget stays one line.
    for (uptr i = 0; i < widget->label.size; i += 1)
    {
        if (widget->label.data[i] == '\n')
        {
            break;
        }
        uiScriptPrintChar(script, widget->label.data[i]);
    }

    uiScriptPrint(script, "\" %d %d %d %d %s ", (int)widget->rect.x, (int)widget->rect.y, (int)widget->rect.w, (int)widget->rect.h, flags);
    if (widget->type != UiWidgetType_TextField && widget->type != UiWidgetType_Value)
    {
        uiScriptPrint(script, "%g\n", (double)widget->value);
        return;
    }

    // NOTE: A field's text instead of the value, quoted with the escapes a script uses: \", \\ and \n.
    uiScriptPrint(script, "\"");
    for (uptr i = 0; i < widget->text.size; i += 1)
    {
        u32 character = widget->text.data[i];
        if (character == '\n')
        {
            uiScriptPrint(script, "\\n");
        }
        else if (character == '"' || character == '\\')
        {
            uiScriptPrint(script, "\\%c", (char)character);
        }
        else
        {
            uiScriptPrintChar(script, character);
        }
    }
    uiScriptPrint(script, "\"\n");
}

static void uiScriptDump(UiScript* script, UiContext* ui)
{
    uiScriptPrint(script, "frame %u\n", ui->frame);
    for (u32 i = 0; ui->last && i < ui->last->count; i += 1)
    {
        uiScriptDumpWidget(script, &ui->last->widgets[i]);
    }
}

// NOTE: 1 when scope ("A/B", or empty) names containers around w, outermost first. Containers in between are skipped.
static b32 uiScriptIsInScope(UiContext* ui, const UiWidget* widget, Str32 scope)
{
    u32 parentId = widget->parentId;
    while (scope.size > 0)
    {
        // NOTE: The innermost name is the last one.
        uptr start = scope.size;
        while (start > 0 && scope.data[start - 1] != '/')
        {
            start -= 1;
        }
        Str32 name =
        {
            .data = scope.data + start,
            .size = scope.size - start,
        };
        scope.size = 0;
        if (start > 0)
        {
            scope.size = start - 1;
        }

        b32 isFound = 0;
        while (parentId && !isFound)
        {
            const UiWidget* container = uidbgFindWidget(ui, parentId);
            if (!container)
            {
                return 0;
            }
            isFound = str32Equals(container->label, name);
            parentId = container->parentId;
        }
        if (!isFound)
        {
            return 0;
        }
    }
    return 1;
}

// NOTE: The command's target in the last finished frame, or 0. "A/B/C" is a widget labeled C inside one labeled B (at
// any depth) inside one labeled A. A trailing [n] takes the n-th match counting from 0; without it the first visible
// match wins, else the first hidden one.
static const UiWidget* uiScriptFindWidget(UiContext* ui, UiCommand* command)
{
    if (command->targetId)
    {
        return uidbgFindWidget(ui, command->targetId);
    }
    if (!ui->last)
    {
        return 0;
    }
    Str32 path = command->target;
    i32 index = -1;
    if (path.size > 0 && path.data[path.size - 1] == ']')
    {
        uptr digitsStart = path.size - 1;
        while (digitsStart > 0 && path.data[digitsStart - 1] >= '0' && path.data[digitsStart - 1] <= '9')
        {
            digitsStart -= 1;
        }
        uptr digitCount = path.size - 1 - digitsStart;
        if (digitCount > 0 && digitCount <= 5 && digitsStart > 0 && path.data[digitsStart - 1] == '[')
        {
            index = 0;
            for (uptr i = digitsStart; i + 1 < path.size; i += 1)
            {
                index = index * 10 + (i32)(path.data[i] - '0');
            }
            path.size = digitsStart - 1;
        }
    }

    uptr labelStart = path.size;
    while (labelStart > 0 && path.data[labelStart - 1] != '/')
    {
        labelStart -= 1;
    }
    Str32 label =
    {
        .data = path.data + labelStart,
        .size = path.size - labelStart,
    };
    Str32 scope =
    {
        .data = path.data,
        .size = 0,
    };
    if (labelStart > 0)
    {
        scope.size = labelStart - 1;
    }

    const UiWidget* firstHidden = 0;
    i32 matchCount = 0;
    for (u32 i = 0; i < ui->last->count; i += 1)
    {
        const UiWidget* widget = &ui->last->widgets[i];
        b32 isMatch = str32Equals(widget->label, label) && uiScriptIsInScope(ui, widget, scope);
        if (!isMatch)
        {
            continue;
        }
        if (index >= 0)
        {
            if (matchCount == index)
            {
                return widget;
            }
            matchCount += 1;
        }
        else if (!(widget->flags & UiWidgetFlag_Hidden))
        {
            return widget;
        }
        else if (!firstHidden)
        {
            firstHidden = widget;
        }
    }
    return firstHidden;
}

// NOTE: Aims the mouse at the center of the command's target. When it isn't on screen, logs an error, ends the run and
// returns 0.
static b32 uiScriptAim(UiScript* script, UiContext* ui, UiCommand* command)
{
    const UiWidget* widget = uiScriptFindWidget(ui, command);
    if (!widget || (widget->flags & UiWidgetFlag_Hidden))
    {
        uiScriptPrint(script, "error line %u: no visible widget \"", command->line);
        uiScriptPrintStr32(script, command->target);
        uiScriptPrint(script, "\"\n");
        uiScriptEnd(script, 1);
        return 0;
    }
    script->mouse = MakeVector2(widget->visible.x + 0.5f * widget->visible.w, widget->visible.y + 0.5f * widget->visible.h);
    return 1;
}

// NOTE: Tests the command's condition on the last finished frame. On a miss, got says what was there instead.
static b32 uiScriptCheck(UiContext* ui, UiCommand* command, const UiWidget** foundWidget, char* got, i32 gotSize)
{
    const UiWidget* widget = uiScriptFindWidget(ui, command);
    *foundWidget = widget;
    if (command->check == UiCheck_Absent)
    {
        stbsp_snprintf(got, gotSize, "present");
        return widget == 0;
    }

    stbsp_snprintf(got, gotSize, "absent");
    if (!widget)
    {
        return 0;
    }

    switch (command->check)
    {
        case UiCheck_Present:
        {
            return 1;
        }
        case UiCheck_Value:
        {
            // NOTE: Compared as the dump prints them, so a value copied from a dump matches.
            char expected[32];
            stbsp_snprintf(expected, sizeof(expected), "%g", (double)command->x);
            stbsp_snprintf(got, gotSize, "%g", (double)widget->value);
            return strcmp(expected, got) == 0;
        }
        case UiCheck_Flags:
        {
            uiScriptFormatFlags(widget->flags, got, gotSize);
            b32 areFlagsSet = (widget->flags & command->flagsSet) == command->flagsSet;
            b32 areFlagsClear = (widget->flags & command->flagsClear) == 0;
            return areFlagsSet && areFlagsClear;
        }
        case UiCheck_Text:
        {
            // NOTE: The widget's line after the failure shows the text.
            if (widget->type != UiWidgetType_TextField && widget->type != UiWidgetType_Value)
            {
                stbsp_snprintf(got, gotSize, "no text value");
                return 0;
            }
            stbsp_snprintf(got, gotSize, "other text");
            return uiScriptIsTextEqual(command->expected, widget->text);
        }
        default:
        {
            InvalidPath;
            return 0;
        }
    }
}

typedef enum UiStepResult
{
    UiStepResult_Busy, // NOTE: Used this update and needs more.
    UiStepResult_Done, // NOTE: Used this update and finished.
    UiStepResult_Instant, // NOTE: Finished without needing an update; the next command can run now.
    UiStepResult_Count
} UiStepResult;

static UiStepResult uiScriptRun(UiScript* script, UiContext* ui, UiCommand* command, SysInput* input, f64 nowSeconds)
{
    u32 step = script->step++;
    switch (command->type)
    {
        case UiCommandType_Click:
        {
            if (step == 0)
            {
                b32 isAimed = uiScriptAim(script, ui, command);
                return isAimed ? UiStepResult_Busy : UiStepResult_Instant;
            }
            uiScriptHoldModifiers(command, input);
            inpSetButton(&script->left, step == 1);
            return step == 1 ? UiStepResult_Busy : UiStepResult_Done;
        }
        case UiCommandType_Drag:
        {
            if (step == 0)
            {
                script->dragStep = v2Scale(MakeVector2(command->x, command->y), ui->scale / (f32)UI_SCRIPT_DRAG_STEPS);
                b32 isAimed = uiScriptAim(script, ui, command);
                return isAimed ? UiStepResult_Busy : UiStepResult_Instant;
            }
            if (step == 1)
            {
                inpSetButton(&script->left, 1);
                return UiStepResult_Busy;
            }
            if (step <= 1 + UI_SCRIPT_DRAG_STEPS)
            {
                script->mouse = v2Add(script->mouse, script->dragStep);
                return UiStepResult_Busy;
            }
            inpSetButton(&script->left, 0);
            return UiStepResult_Done;
        }
        case UiCommandType_Scroll:
        {
            if (step == 0)
            {
                b32 isAimed = uiScriptAim(script, ui, command);
                return isAimed ? UiStepResult_Busy : UiStepResult_Instant;
            }
            script->wheel = command->x;
            return UiStepResult_Done;
        }
        case UiCommandType_Key:
        {
            uiScriptHoldModifiers(command, input);
            inpSetButton(&input->keys[command->key], 1);
            return UiStepResult_Done;
        }
        case UiCommandType_Type:
        {
            uiScriptUnescapeTyped(command->target, input->text, &input->textLength);
            return UiStepResult_Done;
        }
        case UiCommandType_Frames:
        {
            if (command->count == 0)
            {
                return UiStepResult_Instant;
            }
            return step + 1 < command->count ? UiStepResult_Busy : UiStepResult_Done;
        }
        case UiCommandType_Dump:
        {
            uiScriptDump(script, ui);
            return UiStepResult_Instant;
        }
        case UiCommandType_Expect:
        case UiCommandType_Wait:
        {
            if (step == 0)
            {
                script->commandStartSeconds = nowSeconds;
            }

            const UiWidget* widget = 0;
            char got[64];
            b32 isMet = uiScriptCheck(ui, command, &widget, got, sizeof(got));
            if (isMet)
            {
                return step == 0 ? UiStepResult_Instant : UiStepResult_Done;
            }

            b32 isTimedOut = nowSeconds - script->commandStartSeconds >= (f64)command->timeoutSeconds;
            if (command->type == UiCommandType_Wait && !isTimedOut)
            {
                return UiStepResult_Busy;
            }

            uiScriptPrint(script, "fail line %u: expected ", command->line);
            uiScriptPrintStr32(script, command->field);
            if (command->check == UiCheck_Text)
            {
                uiScriptPrint(script, " \"");
                uiScriptPrintStr32(script, command->expected);
                uiScriptPrint(script, "\"");
            }
            else if (command->expected.size)
            {
                uiScriptPrint(script, " ");
                uiScriptPrintStr32(script, command->expected);
            }
            uiScriptPrint(script, ", got %s\n", got);

            if (widget)
            {
                uiScriptDumpWidget(script, widget);
            }
            uiScriptEnd(script, 1);
            return UiStepResult_Instant;
        }
        case UiCommandType_Shot:
        {
            // NOTE: The caller takes the path after this update's frame is built and writes the shot when it renders it.
            if (step == 0)
            {
                script->shotPath = command->target;
                script->isShotPending = 1;
                return UiStepResult_Busy;
            }
            return script->isShotPending ? UiStepResult_Busy : UiStepResult_Done;
        }
        case UiCommandType_ExpectFile:
        case UiCommandType_ExpectFileWithout:
        {
            if (step == 0)
            {
                script->isFileCheckPending = 1;
                return UiStepResult_Busy;
            }
            return UiStepResult_Done;
        }
        case UiCommandType_Dialog:
        {
            script->dialogAnswer = command->target;
            script->hasDialogAnswer = 1;
            return UiStepResult_Instant;
        }
        case UiCommandType_Drop:
        {
            // NOTE: Done, not Instant: the caller takes it in this update, before the next command.
            script->droppedPaths = command->target;
            script->hasDrop = 1;
            return UiStepResult_Done;
        }
        case UiCommandType_LoseDevice:
        {
            // NOTE: Several updates can run before a frame is drawn, so wait until the caller has drawn one and lost the
            // device, else the commands after this one would run before the loss.
            if (step == 0)
            {
                script->shouldLoseDevice = 1;
                return UiStepResult_Busy;
            }
            return script->shouldLoseDevice ? UiStepResult_Busy : UiStepResult_Done;
        }
        default:
        {
            InvalidPath;
            return UiStepResult_Instant;
        }
    }
}

b32 uiScriptStep(UiScript* script, UiContext* ui, SysInput* input, f64 nowSeconds)
{
    script->left.pressCount = 0;
    script->left.releaseCount = 0;
    script->wheel = 0.0f;
    if (script->exitCode >= 0)
    {
        return 0;
    }

    if (script->startSeconds < 0.0)
    {
        script->startSeconds = nowSeconds;
    }
    if (nowSeconds - script->startSeconds > script->timeoutSeconds)
    {
        uiScriptPrint(script, "error: timeout, the script ran over %g s\n", script->timeoutSeconds);
        uiScriptEnd(script, 2);
        return 0;
    }

    // NOTE: Targets are aimed at the last finished frame, so the first update only lets the UI build one.
    b32 hasFrame = ui->last != 0;
    while (hasFrame && script->commandIndex < script->commandCount && script->exitCode < 0)
    {
        UiCommand* command = &script->commands[script->commandIndex];
        if (script->step == 0)
        {
            uiScriptPrint(script, "> line %u: ", command->line);
            uiScriptPrintStr32(script, command->text);
            uiScriptPrint(script, "\n");
        }
        UiStepResult result = uiScriptRun(script, ui, command, input, nowSeconds);
        if (result != UiStepResult_Busy)
        {
            script->commandIndex += 1;
            script->step = 0;
        }
        if (result != UiStepResult_Instant)
        {
            break;
        }
    }
    if (script->commandIndex == script->commandCount && script->exitCode < 0)
    {
        uiScriptEnd(script, 0);
    }

    // NOTE: The script owns the mouse while it runs; a real mouse over the window would fight it.
    input->mouse = script->mouse;
    input->isMouseInWindow = 1;
    input->mouseButtons[MouseButton_Left] = script->left;
    input->wheel = script->wheel;
    return 1;
}

UiScript* uiScriptCreate(MemoryStack* stack, Str8 file, f64 timeoutSeconds)
{
    mmStackGetMarkNamed(stack, "script context");
    UiScript* script = mmStackPush(stack, sizeof(UiScript));
    if (!script)
    {
        return 0;
    }
    memset(script, 0, sizeof(UiScript));

    script->timeoutSeconds = timeoutSeconds;
    script->startSeconds = -1.0;
    script->exitCode = -1;

    Str32 text = utf8ToStr32(stack, file);
    if (file.size > 0 && text.size == 0)
    {
        return 0;
    }

    u32 errorLine = 0;
    b32 isParsed = uiScriptParse(script, text, &errorLine);
    if (!isParsed)
    {
        script->commandCount = 0;
        uiScriptPrint(script, "error line %u: bad command\n", errorLine);
        uiScriptEnd(script, 2);
    }
    return script;
}

Str8 uiScriptTakeDump(UiScript* script)
{
    Str8 dump = {0};
    if (script->hasDumpChanged)
    {
        dump.data = script->dump;
        dump.size = script->dumpSize;
        script->hasDumpChanged = 0;
    }
    return dump;
}

Str32 uiScriptTakeShot(UiScript* script)
{
    Str32 path = script->shotPath;
    Str32 noPath = {0};
    script->shotPath = noPath;
    return path;
}

void uiScriptFinishShot(UiScript* script, b32 wasWritten)
{
    Assert(script->isShotPending);
    UiCommand* command = &script->commands[script->commandIndex];
    script->isShotPending = 0;
    if (!wasWritten)
    {
        uiScriptPrint(script, "error line %u: can't write the shot \"", command->line);
        uiScriptPrintStr32(script, command->target);
        uiScriptPrint(script, "\"\n");
        uiScriptEnd(script, 1);
    }
}

Str32 uiScriptTakeFileCheck(UiScript* script)
{
    Str32 path = {0};
    if (script->isFileCheckPending)
    {
        path = script->commands[script->commandIndex].target;
        script->isFileCheckPending = 0;
    }
    return path;
}

void uiScriptFinishFileCheck(UiScript* script, b32 wasRead, Str32 contents)
{
    UiCommand* command = &script->commands[script->commandIndex];
    b32 isExpected = command->type == UiCommandType_ExpectFileWithout ?
        !uiScriptIsTextIn(command->expected, contents) : uiScriptIsTextEqual(command->expected, contents);
    if (!wasRead || !isExpected)
    {
        uiScriptPrint(script, "fail line %u: %s ", command->line, wasRead ? "unexpected contents of" : "can't read");
        uiScriptPrintStr32(script, command->target);
        uiScriptPrint(script, "\n");
        uiScriptEnd(script, 1);
    }
}

// NOTE: The whole quoted string raw, unescaped, on stack.
static b32 uiScriptUnescapeAll(MemoryStack* stack, Str32 raw, Str32* text)
{
    Str32 empty = {0};
    *text = empty;
    text->data = mmStackPushAligned(stack, raw.size * sizeof(u32), _Alignof(u32));
    if (raw.size && !text->data)
    {
        return 0;
    }

    while (raw.size)
    {
        text->data[text->size] = uiScriptTakeChar(&raw);
        text->size += 1;
    }
    return 1;
}

b32 uiScriptTakeDialogAnswer(UiScript* script, MemoryStack* stack, Str32* answer)
{
    if (!script->hasDialogAnswer)
    {
        return 0;
    }
    script->hasDialogAnswer = 0;
    return uiScriptUnescapeAll(stack, script->dialogAnswer, answer);
}

b32 uiScriptTakeDrop(UiScript* script, MemoryStack* stack, Str32* paths)
{
    if (!script->hasDrop)
    {
        return 0;
    }
    script->hasDrop = 0;
    return uiScriptUnescapeAll(stack, script->droppedPaths, paths);
}

b32 uiScriptTakeDeviceLoss(UiScript* script)
{
    b32 shouldLoseDevice = script->shouldLoseDevice;
    script->shouldLoseDevice = 0;
    return shouldLoseDevice;
}

i32 uiScriptGetExitCode(UiScript* script)
{
    return script->exitCode;
}

#undef MM_SCOPE_NAME
