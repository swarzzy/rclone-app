#define MM_SCOPE_NAME "UI"

#include "ScriptRunner.h"
#include "Image.h"
#include "Renderer.h"
#include "Strings.h"
#include "Utf8.h"

#include <stdlib.h>
#include <string.h>

#include <stb/stb_sprintf.h>

// NOTE: The exit code of a run that can't start, and of a bad script.
#define SRUN_BAD_SCRIPT_EXIT_CODE 2
// NOTE: The window's client size under --ui-script, so rects match on any machine.
#define SRUN_WINDOW_WIDTH 1280
#define SRUN_WINDOW_HEIGHT 720
#define SRUN_DEFAULT_TIMEOUT_SECONDS 60.0
#define SRUN_MESSAGE_SIZE 1024

// NOTE: For a script run that can't start: the reason goes into the dump file, so an automated run sees why, and the
// app exits with 2, like for a bad script.
static void srunFail(ScriptRunner* runner, MemoryStack* scratch, const char* format, Str8 value)
{
    MemoryStackMark mark = mmStackGetMark(scratch);
    char* message = mmStackPush(scratch, SRUN_MESSAGE_SIZE);
    if (message)
    {
        // NOTE: snprintf returns the length it wanted, which a long path can push past the buffer.
        i32 messageSize = stbsp_snprintf(message, SRUN_MESSAGE_SIZE, format, (int)value.size, (const char*)value.data);
        Str8 dump =
        {
            .data = (u8*)message,
            .size = messageSize < SRUN_MESSAGE_SIZE ? (uptr)messageSize : SRUN_MESSAGE_SIZE - 1,
        };
        sysWriteFile(scratch, runner->dumpPath, dump);
    }
    mmStackRewind(scratch, mark);
    sysQuit(SRUN_BAD_SCRIPT_EXIT_CODE);
}

static b32 srunIsArg(Str8 arg, const char* name)
{
    uptr size = strlen(name);
    return arg.size == size && memcmp(arg.data, name, size) == 0;
}

void srunStart(ScriptRunner* runner, MemoryStack* permanent, MemoryStack* scratch, Str8 exeDirectory, Str8* args, u32 argCount)
{
    Str8 scriptPath = {0};
    Str8 timeoutArg = {0};

    runner->dumpPath = Str8Lit("ui-dump.txt");
    for (u32 i = 0; i < argCount; i += 1)
    {
        Str8 value = {0};
        if (i + 1 < argCount)
        {
            value = args[i + 1];
        }

        if (srunIsArg(args[i], "--ui-script"))
        {
            runner->isScriptRequested = 1;
            scriptPath = value;
        }
        else if (value.size && srunIsArg(args[i], "--ui-dump"))
        {
            // NOTE: args die after appInit, so keep a copy.
            Str8 none = {0};
            Str8 copy = str8Concat(permanent, value, none);
            runner->dumpPath = copy.data ? copy : runner->dumpPath;
        }
        else if (srunIsArg(args[i], "--ui-timeout"))
        {
            timeoutArg = value;
        }
    }
    if (!runner->isScriptRequested)
    {
        return;
    }
    if (!scriptPath.size)
    {
        srunFail(runner, scratch, "error: missing path after \"%.*s\"\nend fail\n", Str8Lit("--ui-script"));
        return;
    }

    f64 timeoutSeconds = SRUN_DEFAULT_TIMEOUT_SECONDS;
    if (timeoutArg.size)
    {
        char number[32] = {0};
        char* end = 0;
        if (timeoutArg.size < sizeof(number))
        {
            memcpy(number, timeoutArg.data, timeoutArg.size);
            timeoutSeconds = strtod(number, &end);
        }
        if (end != number + timeoutArg.size || timeoutSeconds <= 0.0)
        {
            srunFail(runner, scratch, "error: bad --ui-timeout \"%.*s\"\nend fail\n", timeoutArg);
            return;
        }
    }

    SysReadFileResult scriptFile = sysReadFile(permanent, scriptPath);
    if (!scriptFile.wasRead)
    {
        srunFail(runner, scratch, "error: can't read the script \"%.*s\"\nend fail\n", scriptPath);
        return;
    }

    Str8 empty = {0};
    runner->exeDirectory = str8Concat(permanent, exeDirectory, empty);
    runner->script = uiScriptCreate(permanent, scriptFile.data, timeoutSeconds);

    if (!runner->exeDirectory.data || !runner->script)
    {
        srunFail(runner, scratch, "error: can't initialize the script \"%.*s\"\nend fail\n", scriptPath);
        return;
    }
    sysSetWindowSize(SRUN_WINDOW_WIDTH, SRUN_WINDOW_HEIGHT);
}

b32 srunBeginUpdate(ScriptRunner* runner, UiContext* ui, SysInput* input)
{
    runner->windowWidth = input->windowWidth;
    runner->windowHeight = input->windowHeight;
    if (!runner->script)
    {
        return 0;
    }
    input->dpiScale = 1.0f; // NOTE: Scale 1, so a script's rects and values match on any monitor.
    f64 nowSeconds = sysGetSeconds();
    return uiScriptStep(runner->script, ui, input, nowSeconds);
}

void srunEndUpdate(ScriptRunner* runner, MemoryStack* scratch)
{
    if (!runner->script)
    {
        return;
    }

    Str32 fileCheckPath = uiScriptTakeFileCheck(runner->script);
    if (fileCheckPath.size)
    {
        MemoryStackMark mark = mmStackGetMark(scratch);
        Str8 fileName = utf8FromStr32(scratch, fileCheckPath);
        Str8 filePath = str8Concat(scratch, runner->exeDirectory, fileName);
        SysReadFileResult file = {0};
        if (runner->exeDirectory.data && fileName.data && filePath.data)
        {
            file = sysReadFile(scratch, filePath);
        }
        Str32 contents = utf8ToStr32(scratch, file.data);
        b32 wasRead = file.wasRead && (!file.data.size || contents.data);
        uiScriptFinishFileCheck(runner->script, wasRead, contents);
        mmStackRewind(scratch, mark);
    }

    Str8 dump = uiScriptTakeDump(runner->script);
    if (dump.size)
    {
        sysWriteFile(scratch, runner->dumpPath, dump);
    }

    i32 exitCode = uiScriptGetExitCode(runner->script);
    if (exitCode >= 0)
    {
        sysQuit(exitCode);
    }
}

// NOTE: One path per line of text, each joined to the exe's folder. 0 when there are none.
static b32 srunSplitPaths(ScriptRunner* runner, MemoryStack* stack, Str32 text, Str8** paths, u32* pathCount)
{
    if (!text.size)
    {
        return 0;
    }

    u32 lineCount = 1;
    for (uptr i = 0; i < text.size; i += 1)
    {
        lineCount += text.data[i] == '\n';
    }

    *paths = mmStackPushAligned(stack, lineCount * sizeof(Str8), _Alignof(Str8));
    if (!*paths)
    {
        return 0;
    }

    uptr lineStart = 0;
    for (u32 lineIndex = 0; lineIndex < lineCount; lineIndex += 1)
    {
        uptr lineEnd = lineStart;
        while (lineEnd < text.size && text.data[lineEnd] != '\n')
        {
            lineEnd += 1;
        }
        Str32 line =
        {
            .data = text.data + lineStart,
            .size = lineEnd - lineStart,
        };

        Str8 name = utf8FromStr32(stack, line);
        (*paths)[lineIndex] = str8Concat(stack, runner->exeDirectory, name);
        if ((line.size && !name.data) || !(*paths)[lineIndex].data)
        {
            return 0;
        }
        lineStart = lineEnd + 1;
    }
    *pathCount = lineCount;
    return 1;
}

b32 srunTakeDialogPaths(ScriptRunner* runner, MemoryStack* stack, Str8** paths, u32* pathCount)
{
    Str32 answer = {0};
    b32 isAnswered = runner->script && uiScriptTakeDialogAnswer(runner->script, stack, &answer);
    return isAnswered && srunSplitPaths(runner, stack, answer, paths, pathCount);
}

b32 srunTakeDroppedPaths(ScriptRunner* runner, MemoryStack* stack, Str8** paths, u32* pathCount)
{
    Str32 dropped = {0};
    b32 isDropped = runner->script && uiScriptTakeDrop(runner->script, stack, &dropped);
    return isDropped && srunSplitPaths(runner, stack, dropped, paths, pathCount);
}

// NOTE: Writes the back buffer, which holds the frame just submitted, to a PNG.
static b32 srunWriteShot(ScriptRunner* runner, MemoryStack* scratch, Str8 path)
{
    uptr size = (uptr)runner->windowWidth * runner->windowHeight * sizeof(u32);
    mmStackGetMarkNamed(scratch, "screenshot pixels");
    u32* pixels = mmStackPushAligned(scratch, size, _Alignof(u32));
    Image shot =
    {
        .pixels = pixels,
        .width = runner->windowWidth,
        .height = runner->windowHeight,
    };
    b32 wasRead = shot.pixels && rReadPixels(shot.pixels, shot.width, shot.height);
    return wasRead && imgWritePng(scratch, path, &shot);
}

void srunEndRender(ScriptRunner* runner, MemoryStack* scratch)
{
    if (!runner->script)
    {
        return;
    }

    MemoryStackMark mark = mmStackGetMark(scratch);
    Str32 path = uiScriptTakeShot(runner->script);
    if (path.size)
    {
        Str8 fileName = utf8FromStr32(scratch, path);
        b32 isWritten = srunWriteShot(runner, scratch, fileName);
        uiScriptFinishShot(runner->script, isWritten);
    }

    mmStackRewind(scratch, mark);
    b32 shouldLoseDevice = uiScriptTakeDeviceLoss(runner->script);
    if (shouldLoseDevice)
    {
        rLoseDevice();
    }
}

#undef MM_SCOPE_NAME
