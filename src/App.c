#include "App.h"
#include "Image.h"
#include "Ui.h"
#include "UiScript.h"

#include <stdio.h>
#include <string.h>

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
    MemoryStack permanent;
    MemoryStack scratch; // NOTE: Rewound after every update.
    UiContext ui;
    DrawList list;
    UiIcon icons[AppIcon_Count];

    UiScript script;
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
        MemoryStackMark mark = mmStackGetMark(&g_App.scratch);
        Str8 name =
        {
            .data = (u8*)names[i],
            .size = strlen(names[i]),
        };
        Str8 path = appConcat(&g_App.scratch, appConcat(&g_App.scratch, exeDirectory, Str8Lit("assets/icons/")), name);
        Image image = {0};
        // NOTE: A missing or broken icon stays zeroed, and the UI draws a placeholder square for it.
        if (path.data && imgLoadPng(&g_App.permanent, &g_App.scratch, path, &image))
        {
            UiIcon icon =
            {
                .texture = rCreateTexture(image.pixels, image.width, image.height),
                .width = image.width,
                .height = image.height,
            };
            g_App.icons[i] = icon;
        }
        mmStackRewind(&g_App.scratch, mark);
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

    UiScript* script = &g_App.script;
    Str8 text = {0};
    u32 errorLine = 0;
    if (!platformReadFile(&g_App.permanent, scriptPath, &text))
    {
        script->dumpSize = (uptr)snprintf((char*)script->dump, sizeof(script->dump), "error: can't read the script \"%.*s\"\n", (int)scriptPath.size, (const char*)scriptPath.data);
        script->quit = 1;
        script->dumpChanged = 1;
    }
    else if (!uiScriptParse(script, text, &errorLine))
    {
        script->dumpSize = (uptr)snprintf((char*)script->dump, sizeof(script->dump), "error line %u: bad command\n", errorLine);
        script->quit = 1;
        script->dumpChanged = 1;
    }
}

b32 appInit(Str8 exeDirectory, Str8* args, u32 argCount)
{
    uptr permanentSize = Megabytes(16);
    uptr scratchSize = Megabytes(16);
    g_App.permanent = mmStackCreate(platformAllocPages(permanentSize), permanentSize);
    g_App.scratch = mmStackCreate(platformAllocPages(scratchSize), scratchSize);
    if (!g_App.permanent.memory || !g_App.scratch.memory)
    {
        return 0;
    }
    appLoadIcons(exeDirectory);
    appLoadScript(args, argCount);
    g_App.bandwidth = 50.0f;
    return 1;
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

b32 appUpdate(PlatformInput* input, f32 dt)
{
    (void)dt;
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    PlatformInput frameInput = *input;
    b32 scriptRunning = uiScriptStep(&g_App.script, &g_App.ui, &frameInput);

    uiBegin(&g_App.ui, &frameInput, &g_App.list);
    appDemo(&g_App.ui);
    b32 changed = uiEnd(&g_App.ui);

    if (g_App.script.dumpChanged)
    {
        Str8 dump =
        {
            .data = g_App.script.dump,
            .size = g_App.script.dumpSize,
        };
        platformWriteFile(&g_App.scratch, g_App.dumpPath, dump);
        g_App.script.dumpChanged = 0;
    }
    if (g_App.script.quit)
    {
        platformQuit();
    }
    mmStackRewind(&g_App.scratch, (MemoryStackMark){0});
    return changed || scriptRunning;
}

const DrawList* appRender(void)
{
    return &g_App.list;
}
