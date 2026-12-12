#include "App.h"
#include "Image.h"
#include "Rclone.h"
#include "Ui.h"
#include "UiScript.h"
#include "Utf8.h"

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

// NOTE: The window's client size under --ui-script, so rects match on any machine.
#define APP_SCRIPT_WINDOW_WIDTH 1280
#define APP_SCRIPT_WINDOW_HEIGHT 720

typedef enum AppIcon
{
    AppIcon_Folder,
    AppIcon_File,
    AppIcon_Cloud,
    AppIcon_Sync,
    AppIcon_Count
} AppIcon;

typedef enum AppFont
{
    AppFont_Roboto,
    AppFont_Neucha,
    AppFont_Count
} AppFont;

typedef struct AppState
{
    // NOTE: permanent lives as long as the app. frame is rewound after every update: put per-frame data
    // and scratch work there, the latter under a mark of its own.
    MemoryStack permanent;
    MemoryStack frame;
    TextContext* text;
    TextFont* fonts[AppFont_Count];
    UiContext* ui;
    DrawList list;
    UiIcon icons[AppIcon_Count];

    UiScript* script; // NOTE: 0 without --ui-script.
    Str8 dumpPath;
    u32 windowWidth; // NOTE: The last update's, for shots.
    u32 windowHeight;

    // NOTE: Demo screen state.
    b32 syncing;
    f32 bandwidth;
    u32 remote;
    UiScroll files;
    UiScroll limits;
    f32 limitValues[12];
    u32 textFont;
    u32 textAlign;
    u32 textVAlign;
    f32 textSize;
    f32 textLineHeight;
    f32 textSpacing;
    f32 textWidth;
    b32 textMarkup;
    UiScroll textPreview;
    u32 nameChars[256];
    u32 secretChars[256];
    u32 notesChars[4096];
    UiTextBuffer name;
    UiTextBuffer secret;
    UiTextBuffer notes;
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
        // NOTE: A missing or broken icon keeps texture 0 with a size, and the UI draws a placeholder square for it.
        UiIcon icon =
        {
            .width = 16,
            .height = 16,
        };
        if (path.data && imgLoadPng(&g_App.permanent, &g_App.frame, path, &image))
        {
            icon.texture = rCreateTexture(image.pixels, image.width, image.height, RenderFormat_Rgba8);
            icon.width = image.width;
            icon.height = image.height;
        }
        g_App.icons[i] = icon;
        mmStackRewind(&g_App.frame, mark);
    }
}

// NOTE: Fonts ship in assets/fonts next to the exe. A missing one stays 0, and text in it isn't drawn.
static void appLoadFonts(Str8 exeDirectory)
{
    static const char* names[AppFont_Count] = {"Roboto-Medium.ttf", "Neucha-Regular.ttf"};
    for (u32 i = 0; i < AppFont_Count; i += 1)
    {
        MemoryStackMark mark = mmStackGetMark(&g_App.frame);
        Str8 name =
        {
            .data = (u8*)names[i],
            .size = strlen(names[i]),
        };
        Str8 path = appConcat(&g_App.frame, appConcat(&g_App.frame, exeDirectory, Str8Lit("assets/fonts/")), name);
        MemoryStackMark fileMark = mmStackGetMark(&g_App.permanent);
        Str8 file = {0};
        if (path.data && sysReadFile(&g_App.permanent, path, &file))
        {
            g_App.fonts[i] = txtAddFont(g_App.text, file);
        }
        if (!g_App.fonts[i])
        {
            LogError("can't load the font %s", names[i]);
            mmStackRewind(&g_App.permanent, fileMark);
        }
        mmStackRewind(&g_App.frame, mark);
    }
}

// NOTE: For a script run that can't start: the reason goes into the dump file, so an automated run sees why, and the
// app exits with 2, like for a bad script.
static void appScriptError(const char* format, Str8 value)
{
    char* message = mmStackPush(&g_App.frame, 1024);
    if (message)
    {
        int messageSize = stbsp_snprintf(message, 1024, format, (int)value.size, (const char*)value.data);
        Str8 dump =
        {
            .data = (u8*)message,
            .size = (uptr)messageSize,
        };
        sysWriteFile(&g_App.frame, g_App.dumpPath, dump);
    }
    mmStackRewind(&g_App.frame, (MemoryStackMark){0});
    sysQuit(2);
}

// NOTE: --ui-script <file> runs a UI test script (UiScript.h); --ui-dump <file> is where its dump goes; --ui-timeout
// <seconds> limits the run.
static void appLoadScript(Str8* args, u32 argCount)
{
    Str8 scriptPath = {0};
    Str8 timeoutArg = {0};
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
        else if (arg.size == 12 && memcmp(arg.data, "--ui-timeout", 12) == 0)
        {
            timeoutArg = value;
        }
    }
    if (!scriptPath.size)
    {
        return;
    }

    f64 timeout = 60.0;
    if (timeoutArg.size)
    {
        char number[32] = {0};
        char* end = 0;
        if (timeoutArg.size < sizeof(number))
        {
            memcpy(number, timeoutArg.data, timeoutArg.size);
            timeout = strtod(number, &end);
        }
        if (end != number + timeoutArg.size || timeout <= 0.0)
        {
            appScriptError("error: bad --ui-timeout \"%.*s\"\nend fail\n", timeoutArg);
            return;
        }
    }
    Str8 text = {0};
    if (!sysReadFile(&g_App.permanent, scriptPath, &text))
    {
        appScriptError("error: can't read the script \"%.*s\"\nend fail\n", scriptPath);
        return;
    }
    g_App.script = uiScriptCreate(&g_App.permanent, text, timeout);
    sysSetWindowSize(APP_SCRIPT_WINDOW_WIDTH, APP_SCRIPT_WINDOW_HEIGHT);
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
    g_App.text = txtCreate(&g_App.permanent);
    if (!g_App.text)
    {
        return 0;
    }
    appLoadFonts(exeDirectory);
    if (g_App.fonts[AppFont_Roboto])
    {
        // NOTE: Printable ASCII, so the first frames don't stall baking the UI's common glyphs.
        txtPrewarm(g_App.text, g_App.fonts[AppFont_Roboto], ' ', '~');
    }
    g_App.ui = uiCreate(&g_App.permanent, g_App.text, g_App.fonts[AppFont_Roboto]);
    if (!g_App.ui)
    {
        return 0;
    }
    appLoadIcons(exeDirectory);
    appLoadScript(args, argCount);
    // NOTE: Nothing calls rclone yet, so the app runs on without it; rcInit logs why it failed.
    rcInit(&g_App.frame, exeDirectory);
    g_App.bandwidth = 50.0f;
    g_App.textSize = 15.0f;
    g_App.textLineHeight = 1.0f;
    g_App.textWidth = 640.0f;
    g_App.textMarkup = 1;
    g_App.name.data = g_App.nameChars;
    g_App.name.capacity = ArrayCount(g_App.nameChars);
    g_App.secret.data = g_App.secretChars;
    g_App.secret.capacity = ArrayCount(g_App.secretChars);
    g_App.notes.data = g_App.notesChars;
    g_App.notes.capacity = ArrayCount(g_App.notesChars);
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
        Str32 typed =
        {
            .data = input->text,
            .size = input->textSize,
        };
        Str8 utf8 = utf8FromStr32(&g_App.frame, typed);
        LogDebug("text \"%.*s\"", (int)utf8.size, (const char*)utf8.data);
    }
}

// NOTE: A label as tall as a button, so it lines up with the widgets in its row.
static void appLabel(UiContext* ui, const char* format, f32 value, f32 width)
{
    char* buffer = mmStackPush(&g_App.frame, 64);
    if (!buffer)
    {
        return;
    }
    int size = stbsp_snprintf(buffer, 64, format, (double)value);
    Str8 formatted =
    {
        .data = (u8*)buffer,
        .size = (uptr)size,
    };
    Str32 label = utf8ToStr32(&g_App.frame, formatted);
    TextStyle style =
    {
        .font = g_App.fonts[AppFont_Roboto],
        .size = 14.0f,
        .color = DrawColor(160, 164, 176, 255),
        .valign = TextVAlign_Center,
    };
    uiText(ui, label, &style, width, 28.0f);
}

// NOTE: Controls for every TextStyle field and a sample to try them on.
static void appTextDemo(UiContext* ui)
{
    UiItem aligns[] =
    {
        {.label = Str32Lit("Left")},
        {.label = Str32Lit("Center")},
        {.label = Str32Lit("Right")},
        {.label = Str32Lit("Justify")},
    };
    UiItem valigns[] =
    {
        {.label = Str32Lit("Top")},
        {.label = Str32Lit("Middle")},
        {.label = Str32Lit("Bottom")},
    };
    uiBeginRow(ui);
    UiItem fonts[] =
    {
        {.label = Str32Lit("Roboto")},
        {.label = Str32Lit("Neucha")},
    };
    appLabel(ui, "Text", 0.0f, 40);
    uiDropdown(ui, Str32Lit("Font"), fonts, ArrayCount(fonts), &g_App.textFont, 120);
    uiDropdown(ui, Str32Lit("Align"), aligns, ArrayCount(aligns), &g_App.textAlign, 120);
    uiDropdown(ui, Str32Lit("Vertical"), valigns, ArrayCount(valigns), &g_App.textVAlign, 120);
    Str32 markupLabel = g_App.textMarkup ? Str32Lit("Markup: on") : Str32Lit("Markup: off");
    if (uiButton(ui, markupLabel, 130))
    {
        g_App.textMarkup = !g_App.textMarkup;
    }
    uiEndRow(ui);

    uiBeginRow(ui);
    appLabel(ui, "Size %.0f", g_App.textSize, 70);
    uiSlider(ui, Str32Lit("Size"), &g_App.textSize, 8.0f, 48.0f, 150);
    appLabel(ui, "Line height %.2f", g_App.textLineHeight, 120);
    uiSlider(ui, Str32Lit("Line height"), &g_App.textLineHeight, 0.8f, 2.5f, 150);
    appLabel(ui, "Spacing %.1f", g_App.textSpacing, 90);
    uiSlider(ui, Str32Lit("Spacing"), &g_App.textSpacing, -2.0f, 10.0f, 150);
    appLabel(ui, "Width %.0f", g_App.textWidth, 80);
    uiSlider(ui, Str32Lit("Width"), &g_App.textWidth, 150.0f, 1200.0f, 150);
    uiEndRow(ui);

    Str32 sample = Str32Lit(
        "<size=22><color=#7fb2ff>Text rendering</color></size>\n"
        "The quick brown fox jumps over the lazy dog. <color=#ff9f43>Inline tags</color> change "
        "<size=22>size</size> and <color=#5ee08a>color</color>, and they <size=19><color=#ff6b81>nest</color></size>. "
        "Long lines wrap at the box edge; justify stretches the spaces of every wrapped line.\n"
        "Кириллица, Ελληνικά, Tiếng Việt, Ærøskøbing, Straße, ½ € № ∑ √ ∞.");
    TextStyle style =
    {
        .font = g_App.fonts[g_App.textFont],
        .size = g_App.textSize,
        .color = DrawColor(225, 227, 232, 255),
        .lineHeight = g_App.textLineHeight,
        .letterSpacing = g_App.textSpacing,
        .align = (TextAlign)g_App.textAlign,
        .valign = (TextVAlign)g_App.textVAlign,
        .wrap = 1,
        .markup = g_App.textMarkup,
    };
    // NOTE: In a scrollview for its background, sized to fit it exactly, so it never scrolls.
    f32 height = 220.0f;
    uiBeginScroll(ui, Str32Lit("Preview"), &g_App.textPreview, g_App.textWidth, height);
    uiText(ui, sample, &style, 0, height - 12.0f);
    uiEndScroll(ui);
}

// NOTE: The demo screen uses every widget, so it doubles as the target for UI test scripts.
static void appDemo(UiContext* ui)
{
    uiBeginRow(ui);
    if (uiIconButton(ui, Str32Lit("Sync"), g_App.icons[AppIcon_Sync], 120))
    {
        g_App.syncing = !g_App.syncing;
    }
    uiIconButton(ui, Str32Lit("Add folder"), g_App.icons[AppIcon_Folder], 160);
    uiIconButton(ui, Str32Lit("Remotes"), g_App.icons[AppIcon_Cloud], 140);
    if (uiButton(ui, Str32Lit("Reset"), 100))
    {
        g_App.bandwidth = 50.0f;
        g_App.remote = 0;
    }
    uiIcon(ui, Str32Lit("Status"), g_App.icons[g_App.syncing ? AppIcon_Sync : AppIcon_File]);
    uiEndRow(ui);

    UiItem remotes[] =
    {
        {Str32Lit("Local disk"), g_App.icons[AppIcon_Folder]},
        {Str32Lit("S3 bucket"), g_App.icons[AppIcon_Cloud]},
        {Str32Lit("Backup archive"), g_App.icons[AppIcon_File]},
        {Str32Lit("Missing icon"), {.width = 16, .height = 16}},
    };
    uiBeginRow(ui);
    uiDropdown(ui, Str32Lit("Remote"), remotes, ArrayCount(remotes), &g_App.remote, 220);
    uiSlider(ui, Str32Lit("Bandwidth"), &g_App.bandwidth, 0.0f, 100.0f, 260);
    uiEndRow(ui);

    uiBeginRow(ui);
    appLabel(ui, "Name:", 0.0f, 50);
    uiTextField(ui, Str32Lit("Name"), &g_App.name, 0, 300, 0);
    appLabel(ui, "Secret:", 0.0f, 50);
    uiTextField(ui, Str32Lit("Secret"), &g_App.secret, UiTextFlag_Password, 300, 0);
    uiEndRow(ui);
    uiBeginRow(ui);
    appLabel(ui, "Notes:", 0.0f, 50);
    uiTextField(ui, Str32Lit("Notes"), &g_App.notes, UiTextFlag_Multiline, 662, 64);
    uiEndRow(ui);

    appTextDemo(ui);

    uiBeginScroll(ui, Str32Lit("Files"), &g_App.files, 0, 0);
    for (u32 i = 0; i < 30; i += 1)
    {
        uiPushIndex(ui, i);
        uiBeginRow(ui);
        uiIcon(ui, Str32Lit("Kind"), g_App.icons[i % 3 == 0 ? AppIcon_Folder : AppIcon_File]);
        uiButton(ui, Str32Lit("Open"), 0);
        uiEndRow(ui);
        uiPopId(ui);

        if (i == 9)
        {
            // NOTE: A nested scrollview, to check clipping and that the wheel goes to the innermost one.
            uiBeginScroll(ui, Str32Lit("Limits"), &g_App.limits, 0, 140);
            for (u32 j = 0; j < ArrayCount(g_App.limitValues); j += 1)
            {
                uiPushIndex(ui, j);
                uiSlider(ui, Str32Lit("Limit"), &g_App.limitValues[j], 0.0f, 10.0f, 0);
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
    g_App.windowWidth = input->windowWidth;
    g_App.windowHeight = input->windowHeight;
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 scriptRunning = 0;
    if (g_App.script)
    {
        frameInput.dpiScale = 1.0f; // NOTE: Scale 1, so a script's rects and values match on any monitor.
        scriptRunning = uiScriptStep(g_App.script, g_App.ui, &frameInput, sysGetSeconds());
    }
    // NOTE: The UI keeps its own clipboard. A script run leaves the OS one alone, so tests use only the UI's.
    if (!g_App.script && uiWantsPaste(g_App.ui, &frameInput))
    {
        // NOTE: Busy, or too big for the frame stack: the UI's clipboard stays as it was.
        Str8 clipboard = {0};
        if (sysGetClipboardText(&g_App.frame, &clipboard))
        {
            Str32 converted = utf8ToStr32(&g_App.frame, clipboard);
            if (clipboard.size == 0 || converted.size > 0)
            {
                uiSetClipboard(g_App.ui, converted);
            }
        }
    }

    uiBegin(g_App.ui, &frameInput, &g_App.list);
    appDemo(g_App.ui);
    b32 changed = uiEnd(g_App.ui);
    Str32 copied = uiGetCopiedText(g_App.ui);
    if (!g_App.script && copied.size)
    {
        sysSetClipboardText(utf8FromStr32(&g_App.frame, copied));
    }

    if (g_App.script)
    {
        Str8 dump = uiScriptTakeDump(g_App.script);
        if (dump.size)
        {
            sysWriteFile(&g_App.frame, g_App.dumpPath, dump);
        }
        i32 exitCode = uiScriptExitCode(g_App.script);
        if (exitCode >= 0)
        {
            sysQuit(exitCode);
        }
    }
    mmStackRewind(&g_App.frame, (MemoryStackMark){0});
    return changed || scriptRunning;
}

// NOTE: Writes the back buffer, which holds the frame just submitted, to a PNG.
static b32 appWriteShot(Str8 path)
{
    MemoryStackMark mark = mmStackGetMark(&g_App.frame);
    uptr size = (uptr)g_App.windowWidth * g_App.windowHeight * sizeof(u32);
    Image shot =
    {
        .pixels = mmStackPushAligned(&g_App.frame, size, _Alignof(u32)),
        .width = g_App.windowWidth,
        .height = g_App.windowHeight,
    };
    b32 ok = shot.pixels && rReadPixels(shot.pixels, shot.width, shot.height);
    ok = ok && imgWritePng(&g_App.frame, path, &shot);
    mmStackRewind(&g_App.frame, mark);
    return ok;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    if (!g_App.script)
    {
        return;
    }
    Str32 path = uiScriptTakeShot(g_App.script);
    if (path.size)
    {
        uiScriptShotDone(g_App.script, appWriteShot(utf8FromStr32(&g_App.frame, path)));
    }
    if (uiScriptTakeDeviceLoss(g_App.script))
    {
        rLoseDevice();
    }
}
