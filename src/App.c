#include "App.h"
#include "Image.h"
#include "Ui.h"
#include "UiScript.h"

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

typedef enum AppIcon
{
    AppIcon_Folder,
    AppIcon_File,
    AppIcon_Cloud,
    AppIcon_Sync,
    AppIcon_Count
} AppIcon;

typedef struct AppState
{
    // NOTE: permanent lives as long as the app. frame is rewound after every update: put per-frame data
    // and scratch work there, the latter under a mark of its own.
    MemoryStack permanent;
    MemoryStack frame;
    UiContext* ui;
    DrawList list;
    UiIcon icons[AppIcon_Count];

    UiScript* script; // NOTE: 0 without --ui-script.
    Str8 dumpPath;

    // NOTE: Demo screen state.
    b32 syncing;
    f32 bandwidth;
    u32 remote;
    UiScroll files;
    UiScroll limits;
    f32 limitValues[12];
} AppState;

static AppState g_App;

static Str8 appConcat(MemoryStack* stack, Str8 a, Str8 b)
{
    Str8 result = {0};
    result.data = mmStackPushAligned(stack, a.size + b.size, 1);
    if (!result.data)
    {
        return result;
    }
    result.size = a.size + b.size;
    memcpy(result.data, a.data, a.size);
    memcpy(result.data + a.size, b.data, b.size);
    return result;
}

static void appLoadIcons(Str8 exeDirectory)
{
    static const char* names[AppIcon_Count] = {"folder.png", "file.png", "cloud.png", "sync.png"};
    for (u32 i = 0; i < AppIcon_Count; i += 1)
    {
        MemoryStackMark mark = mmStackGetMark(&g_App.frame);
        Str8 name =
        {
            .data = (u8*)names[i],
            .size = strlen(names[i]),
        };
        Str8 path = appConcat(&g_App.frame, appConcat(&g_App.frame, exeDirectory, Str8Lit("assets/icons/")), name);
        Image image = {0};
        // NOTE: A missing or broken icon stays zeroed, and the UI draws a placeholder square for it.
        if (path.data && imgLoadPng(&g_App.permanent, &g_App.frame, path, &image))
        {
            UiIcon icon =
            {
                .texture = rCreateTexture(image.pixels, image.width, image.height),
                .width = image.width,
                .height = image.height,
            };
            g_App.icons[i] = icon;
        }
        mmStackRewind(&g_App.frame, mark);
    }
}

// NOTE: --ui-script <file> runs a UI test script (UiScript.h); --ui-dump <file> is where its dump goes.
static void appLoadScript(Str8* args, u32 argCount)
{
    Str8 scriptPath = {0};
    g_App.dumpPath = Str8Lit("ui-dump.txt");
    for (u32 i = 0; i + 1 < argCount; i += 1)
    {
        Str8 arg = args[i];
        Str8 value = args[i + 1];
        if (arg.size == 11 && memcmp(arg.data, "--ui-script", 11) == 0)
        {
            scriptPath = value;
        }
        else if (arg.size == 9 && memcmp(arg.data, "--ui-dump", 9) == 0)
        {
            // NOTE: args die after appInit, so keep a copy.
            Str8 copy = appConcat(&g_App.permanent, value, (Str8){0});
            g_App.dumpPath = copy.data ? copy : g_App.dumpPath;
        }
    }
    if (!scriptPath.size)
    {
        return;
    }

    Str8 text = {0};
    if (!sysReadFile(&g_App.permanent, scriptPath, &text))
    {
        // NOTE: Into the dump file too, so an automated run sees why it got no dump.
        char* message = mmStackPush(&g_App.frame, 1024);
        int pathSize = (int)scriptPath.size;
        const char* path = (const char*)scriptPath.data;
        int messageSize = stbsp_snprintf(message, 1024, "error: can't read the script \"%.*s\"\n", pathSize, path);
        Str8 dump =
        {
            .data = (u8*)message,
            .size = (uptr)messageSize,
        };
        sysWriteFile(&g_App.frame, g_App.dumpPath, dump);
        mmStackRewind(&g_App.frame, (MemoryStackMark){0});
        sysQuit();
        return;
    }
    g_App.script = uiScriptCreate(&g_App.permanent, text);
}

b32 appInit(Str8 exeDirectory, Str8* args, u32 argCount)
{
    // NOTE: Address space only; pages are committed as the stacks grow.
    g_App.permanent = mmStackReserve(Gigabytes(1));
    g_App.frame = mmStackReserve(Gigabytes(1));
    if (!g_App.permanent.memory || !g_App.frame.memory)
    {
        return 0;
    }
    g_App.ui = uiCreate(&g_App.permanent);
    if (!g_App.ui)
    {
        return 0;
    }
    appLoadIcons(exeDirectory);
    appLoadScript(args, argCount);
    g_App.bandwidth = 50.0f;
    return 1;
}

static const char* appKeyName(Key key, char* buffer, u32 bufferSize)
{
    static const char* names[Key_A] =
    {
        [Key_None] = "None",
        [Key_Tab] = "Tab",
        [Key_Left] = "Left",
        [Key_Right] = "Right",
        [Key_Up] = "Up",
        [Key_Down] = "Down",
        [Key_PageUp] = "PageUp",
        [Key_PageDown] = "PageDown",
        [Key_Home] = "Home",
        [Key_End] = "End",
        [Key_Insert] = "Insert",
        [Key_Delete] = "Delete",
        [Key_Backspace] = "Backspace",
        [Key_Space] = "Space",
        [Key_Enter] = "Enter",
        [Key_Escape] = "Escape",
        [Key_Shift] = "Shift",
        [Key_Ctrl] = "Ctrl",
        [Key_Alt] = "Alt",
    };
    if (key < Key_A)
    {
        return names[key];
    }
    if (key <= Key_Z)
    {
        stbsp_snprintf(buffer, (int)bufferSize, "%c", 'A' + (key - Key_A));
    }
    else
    {
        stbsp_snprintf(buffer, (int)bufferSize, "F%d", 1 + (key - Key_F1));
    }
    return buffer;
}

// NOTE: Test aid: every input event the app sees goes to the log (debug builds only).
static void appLogInput(SysInput* input)
{
    char nameBuffer[8];
    for (u32 i = 0; i < Key_Count; i += 1)
    {
        ButtonState* key = &input->keys[i];
        if (key->pressCount || key->releaseCount)
        {
            const char* name = appKeyName((Key)i, nameBuffer, sizeof(nameBuffer));
            LogDebug("key %s: down %d, pressed %u, released %u", name, key->down, key->pressCount, key->releaseCount);
        }
    }
    static const char* buttonNames[MouseButton_Count] = {"left", "right", "middle"};
    for (u32 i = 0; i < MouseButton_Count; i += 1)
    {
        ButtonState* button = &input->mouseButtons[i];
        if (button->pressCount || button->releaseCount)
        {
            LogDebug("mouse %s: down %d, pressed %u, released %u at %.0f, %.0f", buttonNames[i], button->down,
                     button->pressCount, button->releaseCount, input->mouse.x, input->mouse.y);
        }
    }
    if (input->wheel != 0.0f || input->wheelX != 0.0f)
    {
        LogDebug("wheel %.2f, %.2f", input->wheel, input->wheelX);
    }
    if (input->textSize > 0)
    {
        LogDebug("text \"%.*s\"", (int)input->textSize, (const char*)input->text);
    }
}

// NOTE: The demo screen uses every widget, so it doubles as the target for UI test scripts.
static void appDemo(UiContext* ui)
{
    uiBeginRow(ui);
    if (uiIconButton(ui, Str8Lit("Sync"), g_App.icons[AppIcon_Sync], 120))
    {
        g_App.syncing = !g_App.syncing;
    }
    uiIconButton(ui, Str8Lit("Add folder"), g_App.icons[AppIcon_Folder], 160);
    uiIconButton(ui, Str8Lit("Remotes"), g_App.icons[AppIcon_Cloud], 140);
    if (uiButton(ui, Str8Lit("Reset"), 100))
    {
        g_App.bandwidth = 50.0f;
        g_App.remote = 0;
    }
    uiIcon(ui, Str8Lit("Status"), g_App.icons[g_App.syncing ? AppIcon_Sync : AppIcon_File]);
    uiEndRow(ui);

    UiItem remotes[] =
    {
        {Str8Lit("Local disk"), g_App.icons[AppIcon_Folder]},
        {Str8Lit("S3 bucket"), g_App.icons[AppIcon_Cloud]},
        {Str8Lit("Backup archive"), g_App.icons[AppIcon_File]},
        {Str8Lit("Missing icon"), {0}},
    };
    uiBeginRow(ui);
    uiDropdown(ui, Str8Lit("Remote"), remotes, ArrayCount(remotes), &g_App.remote, 220);
    uiSlider(ui, Str8Lit("Bandwidth"), &g_App.bandwidth, 0.0f, 100.0f, 260);
    uiEndRow(ui);

    uiBeginScroll(ui, Str8Lit("Files"), &g_App.files, 0, 0);
    for (u32 i = 0; i < 30; i += 1)
    {
        uiPushIndex(ui, i);
        uiBeginRow(ui);
        uiIcon(ui, Str8Lit("Kind"), g_App.icons[i % 3 == 0 ? AppIcon_Folder : AppIcon_File]);
        uiButton(ui, Str8Lit("Open"), 0);
        uiEndRow(ui);
        uiPopId(ui);

        if (i == 9)
        {
            // NOTE: A nested scrollview, to check clipping and that the wheel goes to the innermost one.
            uiBeginScroll(ui, Str8Lit("Limits"), &g_App.limits, 0, 140);
            for (u32 j = 0; j < ArrayCount(g_App.limitValues); j += 1)
            {
                uiPushIndex(ui, j);
                uiSlider(ui, Str8Lit("Limit"), &g_App.limitValues[j], 0.0f, 10.0f, 0);
                uiPopId(ui);
            }
            uiEndScroll(ui);
        }
    }
    uiEndScroll(ui);
}

b32 appUpdate(SysInput* input, f32 dt)
{
    (void)dt;
    appLogInput(input);
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 scriptRunning = 0;
    if (g_App.script)
    {
        scriptRunning = uiScriptStep(g_App.script, g_App.ui, &frameInput);
    }

    uiBegin(g_App.ui, &frameInput, &g_App.list);
    appDemo(g_App.ui);
    b32 changed = uiEnd(g_App.ui);

    if (g_App.script)
    {
        Str8 dump = uiScriptTakeDump(g_App.script);
        if (dump.size)
        {
            sysWriteFile(&g_App.frame, g_App.dumpPath, dump);
        }
        if (uiScriptQuit(g_App.script))
        {
            sysQuit();
        }
    }
    mmStackRewind(&g_App.frame, (MemoryStackMark){0});
    return changed || scriptRunning;
}

const DrawList* appRender(void)
{
    return &g_App.list;
}
