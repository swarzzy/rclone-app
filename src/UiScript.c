#include "UiScript.h"
#include "UiInternal.h"
#include "Input.h" // NOTE: The script fills input the way the platform layer does.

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

typedef enum UiCommandType
{
    UiCommandType_Click,
    UiCommandType_Drag,
    UiCommandType_Scroll,
    UiCommandType_Key,
    UiCommandType_Frames,
    UiCommandType_Dump,
    UiCommandType_Quit,
    UiCommandType_Count
} UiCommandType;

typedef struct UiCommand
{
    UiCommandType type;
    u32 line;
    Str8 target; // NOTE: Points into the script text.
    u32 targetId; // NOTE: Set for a #id target, 0 for a label.
    f32 x; // NOTE: drag dx, scroll notches.
    f32 y;
    Key key;
    u32 count;
} UiCommand;

struct UiScript
{
    UiCommand commands[UI_SCRIPT_MAX_COMMANDS];
    u32 commandCount;
    u32 index;
    u32 step; // NOTE: Updates the current command has run.
    Vector2 mouse;
    Vector2 dragStep;
    ButtonState left;
    f32 wheel;
    b32 quit;
    b32 dumpChanged; // NOTE: Set by every print, cleared by uiScriptTakeDump.
    u8 dump[UI_SCRIPT_DUMP_BYTES];
    uptr dumpSize;
};

static b32 uiScriptIsSpace(u8 c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static b32 uiStrEq(Str8 a, const char* b)
{
    uptr size = strlen(b);
    return a.size == size && memcmp(a.data, b, size) == 0;
}

// NOTE: Splits off the next token of line: a "quoted" string or a run of non-spaces. Returns 0 at the end of the line.
static b32 uiScriptToken(Str8* line, Str8* token)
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
    uptr end = 0;
    if (line->data[0] == '"')
    {
        end = 1;
        while (end < line->size && line->data[end] != '"')
        {
            end += 1;
        }
        token->data = line->data + 1;
        token->size = end - 1;
        if (end < line->size)
        {
            end += 1; // NOTE: Past the closing quote.
        }
    }
    else
    {
        while (end < line->size && !uiScriptIsSpace(line->data[end]))
        {
            end += 1;
        }
        token->data = line->data;
        token->size = end;
    }
    line->data += end;
    line->size -= end;
    return 1;
}

static b32 uiScriptNumber(Str8 token, f32* value)
{
    char buffer[64];
    if (token.size == 0 || token.size >= sizeof(buffer))
    {
        return 0;
    }
    memcpy(buffer, token.data, token.size);
    buffer[token.size] = 0;
    char* end = 0;
    *value = strtof(buffer, &end);
    return end == buffer + token.size;
}

static Key uiScriptKey(Str8 name)
{
    static const struct { const char* name; Key key; } keys[] =
    {
        {"escape", Key_Escape}, {"enter", Key_Enter}, {"tab", Key_Tab}, {"space", Key_Space},
        {"up", Key_Up}, {"down", Key_Down}, {"left", Key_Left}, {"right", Key_Right},
    };
    for (u32 i = 0; i < ArrayCount(keys); i += 1)
    {
        if (uiStrEq(name, keys[i].name))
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

static b32 uiScriptParseLine(Str8 line, UiCommand* command)
{
    Str8 name = {0};
    Str8 args[3] = {0};
    u32 argCount = 0;
    uiScriptToken(&line, &name);
    while (argCount < ArrayCount(args) && uiScriptToken(&line, &args[argCount]))
    {
        argCount += 1;
    }
    Str8 rest = {0};
    if (uiScriptToken(&line, &rest))
    {
        return 0;
    }

    static const struct { const char* name; UiCommandType type; u32 argCount; } commands[] =
    {
        {"click", UiCommandType_Click, 1}, {"drag", UiCommandType_Drag, 3}, {"scroll", UiCommandType_Scroll, 2},
        {"key", UiCommandType_Key, 1}, {"frames", UiCommandType_Frames, 1}, {"dump", UiCommandType_Dump, 0},
        {"quit", UiCommandType_Quit, 0},
    };
    for (u32 i = 0; i < ArrayCount(commands); i += 1)
    {
        if (!uiStrEq(name, commands[i].name))
        {
            continue;
        }
        if (argCount != commands[i].argCount)
        {
            return 0;
        }
        command->type = commands[i].type;
        switch (command->type)
        {
            case UiCommandType_Click:
            case UiCommandType_Drag:
            case UiCommandType_Scroll:
            {
                command->target = args[0];
                if (args[0].size == 9 && args[0].data[0] == '#')
                {
                    char hex[9] = {0};
                    memcpy(hex, args[0].data + 1, 8);
                    char* end = 0;
                    command->targetId = (u32)strtoul(hex, &end, 16);
                    if (end != hex + 8)
                    {
                        return 0;
                    }
                }
                b32 ok = 1;
                if (command->type == UiCommandType_Drag)
                {
                    ok = uiScriptNumber(args[1], &command->x) && uiScriptNumber(args[2], &command->y);
                }
                else if (command->type == UiCommandType_Scroll)
                {
                    ok = uiScriptNumber(args[1], &command->x);
                }
                return ok;
            }
            case UiCommandType_Key:
            {
                command->key = uiScriptKey(args[0]);
                return command->key != Key_None;
            }
            case UiCommandType_Frames:
            {
                f32 count = 0.0f;
                if (!uiScriptNumber(args[0], &count) || count < 0.0f || count > 100000.0f)
                {
                    return 0;
                }
                command->count = (u32)count;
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

static b32 uiScriptParse(UiScript* script, Str8 text, u32* errorLine)
{
    script->commandCount = 0;
    script->index = 0;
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
        Str8 line =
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
        *command = (UiCommand){0};
        command->line = lineNumber;
        if (!uiScriptParseLine(line, command))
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
    uptr left = UI_SCRIPT_DUMP_BYTES - script->dumpSize;
    char* end = (char*)script->dump + script->dumpSize;
    int written = stbsp_vsnprintf(end, (int)left, format, args);
    va_end(args);
    // NOTE: A full buffer keeps what fit; a line cut short is the sign.
    if (written > 0)
    {
        uptr size = (uptr)written;
        if (size >= left)
        {
            size = left - 1;
        }
        script->dumpSize += size;
    }
    script->dumpChanged = 1;
}

static void uiScriptDump(UiScript* script, UiContext* ui)
{
    static const char* flagNames[] = {"hot", "active", "open", "hidden"};
    uiScriptPrint(script, "frame %u\n", ui->frame);
    for (u32 i = 0; ui->last && i < ui->last->count; i += 1)
    {
        const UiWidget* w = &ui->last->widgets[i];
        char flags[64] = "-";
        u32 flagsSize = 0;
        for (u32 bit = 0; bit < ArrayCount(flagNames); bit += 1)
        {
            if (w->flags & (1u << bit))
            {
                const char* separator = flagsSize > 0 ? "," : "";
                int flagsLeft = (int)(sizeof(flags) - flagsSize);
                flagsSize += (u32)stbsp_snprintf(flags + flagsSize, flagsLeft, "%s%s", separator, flagNames[bit]);
            }
        }
        // NOTE: A label is cut at its first newline, so each widget stays one line.
        int labelSize = 0;
        while ((uptr)labelSize < w->label.size && w->label.data[labelSize] != '\n')
        {
            labelSize += 1;
        }
        uiScriptPrint(script, "%08x %08x %s \"%.*s\" %d %d %d %d %s %g\n", w->id, w->parent, uiWidgetTypeName(w->type),
                      labelSize, (const char*)w->label.data, (int)w->rect.x, (int)w->rect.y, (int)w->rect.w, (int)w->rect.h,
                      flags, (double)w->value);
    }
}

// NOTE: Aims the mouse at the centre of the command's target. Returns 0 and logs an error when it isn't on screen.
static b32 uiScriptAim(UiScript* script, UiContext* ui, UiCommand* command)
{
    const UiWidget* widget = uiFindWidget(ui, command->targetId, command->target);
    if (!widget || (widget->flags & UiWidgetFlag_Hidden))
    {
        uiScriptPrint(script, "error line %u: no visible widget \"%.*s\"\n", command->line, (int)command->target.size, (const char*)command->target.data);
        return 0;
    }
    script->mouse = MakeVector2(widget->visible.x + 0.5f * widget->visible.w, widget->visible.y + 0.5f * widget->visible.h);
    return 1;
}

typedef enum UiStepResult
{
    UiStepResult_Busy, // NOTE: Used this update and needs more.
    UiStepResult_Done, // NOTE: Used this update and finished.
    UiStepResult_Instant, // NOTE: Finished without needing an update; the next command can run now.
} UiStepResult;

static UiStepResult uiScriptRun(UiScript* script, UiContext* ui, UiCommand* command, SysInput* input)
{
    u32 step = script->step++;
    switch (command->type)
    {
        case UiCommandType_Click:
        {
            if (step == 0)
            {
                return uiScriptAim(script, ui, command) ? UiStepResult_Busy : UiStepResult_Instant;
            }
            inpButton(&script->left, step == 1);
            return step == 1 ? UiStepResult_Busy : UiStepResult_Done;
        }
        case UiCommandType_Drag:
        {
            if (step == 0)
            {
                script->dragStep = v2Scale(MakeVector2(command->x, command->y), ui->scale / (f32)UI_SCRIPT_DRAG_STEPS);
                return uiScriptAim(script, ui, command) ? UiStepResult_Busy : UiStepResult_Instant;
            }
            if (step == 1)
            {
                inpButton(&script->left, 1);
                return UiStepResult_Busy;
            }
            if (step <= 1 + UI_SCRIPT_DRAG_STEPS)
            {
                script->mouse = v2Add(script->mouse, script->dragStep);
                return UiStepResult_Busy;
            }
            inpButton(&script->left, 0);
            return UiStepResult_Done;
        }
        case UiCommandType_Scroll:
        {
            if (step == 0)
            {
                return uiScriptAim(script, ui, command) ? UiStepResult_Busy : UiStepResult_Instant;
            }
            script->wheel = command->x;
            return UiStepResult_Done;
        }
        case UiCommandType_Key:
        {
            // NOTE: input is the caller's per-update copy, so the key is up again in the next update's copy.
            inpButton(&input->keys[command->key], 1);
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
        case UiCommandType_Quit:
        {
            script->quit = 1;
            return UiStepResult_Instant;
        }
        default:
        {
            InvalidPath;
            return UiStepResult_Instant;
        }
    }
}

b32 uiScriptStep(UiScript* script, UiContext* ui, SysInput* input)
{
    script->left.pressCount = 0;
    script->left.releaseCount = 0;
    script->wheel = 0.0f;
    if (script->index >= script->commandCount || script->quit)
    {
        return 0;
    }

    // NOTE: Targets are aimed at the last finished frame, so the first update only lets the UI build one.
    b32 hasFrame = ui->last != 0;
    while (hasFrame && script->index < script->commandCount && !script->quit)
    {
        UiStepResult result = uiScriptRun(script, ui, &script->commands[script->index], input);
        if (result != UiStepResult_Busy)
        {
            script->index += 1;
            script->step = 0;
        }
        if (result != UiStepResult_Instant)
        {
            break;
        }
    }

    // NOTE: The script owns the mouse while it runs; a real mouse over the window would fight it.
    input->mouse = script->mouse;
    input->mouseInWindow = 1;
    input->mouseButtons[MouseButton_Left] = script->left;
    input->wheel = script->wheel;
    return 1;
}

UiScript* uiScriptCreate(MemoryStack* stack, Str8 text)
{
    UiScript* script = mmStackPush(stack, sizeof(UiScript));
    if (!script)
    {
        return 0;
    }
    memset(script, 0, sizeof(UiScript));
    u32 errorLine = 0;
    if (!uiScriptParse(script, text, &errorLine))
    {
        script->commandCount = 0;
        script->quit = 1;
        uiScriptPrint(script, "error line %u: bad command\n", errorLine);
    }
    return script;
}

Str8 uiScriptTakeDump(UiScript* script)
{
    Str8 dump = {0};
    if (script->dumpChanged)
    {
        dump.data = script->dump;
        dump.size = script->dumpSize;
        script->dumpChanged = 0;
    }
    return dump;
}

b32 uiScriptQuit(UiScript* script)
{
    return script->quit;
}
