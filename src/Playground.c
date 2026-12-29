#define MM_SCOPE_NAME "App"

#include "App.h"
#include "Ui.h"
#include "ScriptRunner.h"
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

#define APP_ICON_SIZE 20.0f

typedef enum AppFont
{
    AppFont_Roboto,
    AppFont_Neucha,
    AppFont_Count
} AppFont;

// NOTE: "Fill atlas" bakes the Chinese codepoints of two Windows fonts, both blocks of one font, then of the next: more
// glyphs than the largest atlas holds.
#define FILL_FONT_COUNT 2
#define FILL_FIRST_IDEOGRAPH 0x4E00u // NOTE: CJK Unified Ideographs, up to 9FA5.
#define FILL_IDEOGRAPH_COUNT 20902u
#define FILL_FIRST_EXTENSION_IDEOGRAPH 0x3400u // NOTE: CJK Extension A, up to 4DB5.
#define FILL_EXTENSION_IDEOGRAPH_COUNT 6582u
#define FILL_FONT_GLYPH_COUNT (FILL_IDEOGRAPH_COUNT + FILL_EXTENSION_IDEOGRAPH_COUNT)
#define FILL_GLYPHS_PER_UPDATE 8
#define FILL_SAMPLE_LENGTH 16

typedef enum AtlasFillState
{
    AtlasFillState_NotStarted,
    AtlasFillState_Baking,
    AtlasFillState_Done, // NOTE: The cache closed, or the fonts ran out of glyphs.
    AtlasFillState_NoFonts,
    AtlasFillState_Count
} AtlasFillState;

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

    ScriptRunner runner;

    // NOTE: Playground screen state.
    b32 isToggled;
    b32 isChecked;
    f32 sliderValue;
    u32 choiceIndex;
    UiScroll filesScroll;
    UiScroll limitsScroll;
    f32 limitValues[12];
    u32 textFont;
    u32 textAlign;
    u32 textVAlign;
    f32 textSize;
    f32 textLineHeight;
    f32 textSpacing;
    f32 textWidth;
    b32 hasTextMarkup;
    UiScroll textPreviewScroll;
    u32 nameChars[256];
    u32 secretChars[256];
    u32 notesChars[4096];
    UiTextBuffer name;
    UiTextBuffer secret;
    UiTextBuffer notes;
    AtlasFillState atlasFillState;
    TextFont* atlasFillFonts[FILL_FONT_COUNT];
    u32 atlasFillNextGlyph; // NOTE: 0..FILL_FONT_COUNT * FILL_FONT_GLYPH_COUNT.
} AppState;

static AppState g_App;

// NOTE: Fonts ship in assets/fonts next to the exe. A missing one stays 0, and text in it isn't drawn.
static void appLoadFonts(Str8 exeDirectory)
{
    static const char* names[AppFont_Count] =
    {
        [AppFont_Roboto] = "Roboto-Medium.ttf",
        [AppFont_Neucha] = "Neucha-Regular.ttf",
    };

    for (u32 i = 0; i < AppFont_Count; i += 1)
    {
        MemoryStackMark mark = mmStackGetMark(&g_App.frame);
        Str8 name =
        {
            .data = (u8*)names[i],
            .size = strlen(names[i]),
        };
        Str8 fontDirectory = str8Concat(&g_App.frame, exeDirectory, Str8Lit("assets/fonts/"));
        Str8 path = str8Concat(&g_App.frame, fontDirectory, name);

        MemoryStackMark fileMark = mmStackGetMark(&g_App.permanent);
        if (path.data)
        {
            SysReadFileResult file = sysReadFile(&g_App.permanent, path);
            if (file.wasRead)
            {
                g_App.fonts[i] = txtAddFont(g_App.text, file.data, &g_App.permanent, &g_App.frame);
            }
        }

        if (!g_App.fonts[i])
        {
            LogError("can't load the font %s", names[i]);
            mmStackRewind(&g_App.permanent, fileMark);
        }
        mmStackRewind(&g_App.frame, mark);
    }
}

// NOTE: From the Windows fonts folder: we don't ship Chinese fonts. Returns 0 when one is missing.
static b32 appLoadAtlasFillFonts(void)
{
    static const char* names[FILL_FONT_COUNT] = {"msyh.ttc", "simsun.ttc"};
    const char* windowsDirectory = getenv("WINDIR");
    if (!windowsDirectory)
    {
        LogError("can't fill the atlas: WINDIR isn't set");
        return 0;
    }

    for (u32 i = 0; i < FILL_FONT_COUNT; i += 1)
    {
        char pathBuffer[512];
        int pathSize = stbsp_snprintf(pathBuffer, sizeof(pathBuffer), "%s/Fonts/%s", windowsDirectory, names[i]);
        Str8 path =
        {
            .data = (u8*)pathBuffer,
            .size = (uptr)pathSize,
        };

        SysReadFileResult file = sysReadFile(&g_App.permanent, path);
        if (file.wasRead)
        {
            g_App.atlasFillFonts[i] = txtAddFont(g_App.text, file.data, &g_App.permanent, &g_App.frame);
        }
        if (!g_App.atlasFillFonts[i])
        {
            LogError("can't fill the atlas: can't load the font %s", pathBuffer);
            return 0;
        }
    }
    return 1;
}

b32 appInit(const SysInfo* systemInfo, Str8 exeDirectory, Str8* args, u32 argCount, b32 isOverlayScript)
{
    (void)systemInfo;
    (void)isOverlayScript;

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

    uiLoadAtlas(&g_App.frame, &g_App.permanent, exeDirectory);
    srunStart(&g_App.runner, &g_App.permanent, &g_App.frame, exeDirectory, args, argCount);

    g_App.sliderValue = 50.0f;
    g_App.textSize = 15.0f;
    g_App.textLineHeight = 1.0f;
    g_App.textWidth = 640.0f;
    g_App.hasTextMarkup = 1;

    g_App.name.data = g_App.nameChars;
    g_App.name.capacity = ArrayCount(g_App.nameChars);
    g_App.secret.data = g_App.secretChars;
    g_App.secret.capacity = ArrayCount(g_App.secretChars);
    g_App.notes.data = g_App.notesChars;
    g_App.notes.capacity = ArrayCount(g_App.notesChars);
    return 1;
}

static const char* appGetKeyName(Key key, char* buffer, u32 bufferSize)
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
            const char* name = appGetKeyName((Key)i, nameBuffer, sizeof(nameBuffer));
            LogDebug("key %s: down %d, pressed %u, released %u", name, key->isDown, key->pressCount, key->releaseCount);
        }
    }

    static const char* buttonNames[MouseButton_Count] =
    {
        [MouseButton_Left] = "left",
        [MouseButton_Right] = "right",
        [MouseButton_Middle] = "middle",
    };
    for (u32 i = 0; i < MouseButton_Count; i += 1)
    {
        ButtonState* button = &input->mouseButtons[i];
        if (button->pressCount || button->releaseCount)
        {
            LogDebug("mouse %s: down %d, pressed %u, released %u at %.0f, %.0f", buttonNames[i], button->isDown,
                     button->pressCount, button->releaseCount, input->mouse.x, input->mouse.y);
        }
    }

    if (input->wheel != 0.0f || input->wheelX != 0.0f)
    {
        LogDebug("wheel %.2f, %.2f", input->wheel, input->wheelX);
    }

    if (input->textLength > 0)
    {
        Str32 typed =
        {
            .data = input->text,
            .size = input->textLength,
        };
        Str8 utf8 = utf8FromStr32(&g_App.frame, typed);
        LogDebug("text \"%.*s\"", (int)utf8.size, (const char*)utf8.data);
    }
}

// NOTE: A label as tall as a button, so it lines up with the widgets in its row.
static void appDrawLabel(UiContext* ui, const char* format, f32 value, f32 width)
{
    static const u32 LABEL_CAPACITY = 64;
    char* buffer = mmStackPush(&g_App.frame, LABEL_CAPACITY);
    if (!buffer)
    {
        return;
    }

    int size = stbsp_snprintf(buffer, (int)LABEL_CAPACITY, format, (double)value);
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

// NOTE: Boxes with radii from square to round, without and with a border.
static void appDrawBoxes(UiContext* ui)
{
    static const f32 radii[] = {0.0f, 2.0f, 4.0f, 8.0f, 14.0f, 40.0f};
    static const u32 borders[] = {0, DrawColor(225, 227, 232, 255)};
    for (u32 border = 0; border < ArrayCount(borders); border += 1)
    {
        for (u32 radius = 0; radius < ArrayCount(radii); radius += 1)
        {
            UiRect rect = uiReserveLayoutRect(ui, 40.0f, 40.0f);
            UiBoxStyle style =
            {
                .fill = DrawColor(48, 110, 200, 255),
                .border = borders[border],
                .radius = radii[radius],
            };
            uiDrawBox(ui, rect, &style);
        }
    }
}

// NOTE: Controls for every TextStyle field and a sample to try them on.
static void appDrawTextPlayground(UiContext* ui)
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
    UiItem fonts[] =
    {
        {.label = Str32Lit("Roboto")},
        {.label = Str32Lit("Neucha")},
    };

    uiBeginRow(ui);
    appDrawLabel(ui, "Text", 0.0f, 40);
    uiDropdown(ui, Str32Lit("Font"), fonts, ArrayCount(fonts), &g_App.textFont, 120);
    uiDropdown(ui, Str32Lit("Align"), aligns, ArrayCount(aligns), &g_App.textAlign, 120);
    uiDropdown(ui, Str32Lit("Vertical"), valigns, ArrayCount(valigns), &g_App.textVAlign, 120);
    Str32 markupLabel = g_App.hasTextMarkup ? Str32Lit("Markup: on") : Str32Lit("Markup: off");
    b32 isMarkupClicked = uiButton(ui, markupLabel, 130);
    if (isMarkupClicked)
    {
        g_App.hasTextMarkup = !g_App.hasTextMarkup;
    }
    uiEndRow(ui);

    uiBeginRow(ui);
    appDrawLabel(ui, "Size %.0f", g_App.textSize, 70);
    uiSlider(ui, Str32Lit("Size"), &g_App.textSize, 8.0f, 48.0f, 150);
    appDrawLabel(ui, "Line height %.2f", g_App.textLineHeight, 120);
    uiSlider(ui, Str32Lit("Line height"), &g_App.textLineHeight, 0.8f, 2.5f, 150);
    appDrawLabel(ui, "Spacing %.1f", g_App.textSpacing, 90);
    uiSlider(ui, Str32Lit("Spacing"), &g_App.textSpacing, -2.0f, 10.0f, 150);
    appDrawLabel(ui, "Width %.0f", g_App.textWidth, 80);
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
        .shouldWrap = 1,
        .hasMarkup = g_App.hasTextMarkup,
    };

    // NOTE: In a scrollview for its background, sized to fit it exactly, so it never scrolls.
    f32 height = 220.0f;
    uiBeginRow(ui);
    uiBeginScroll(ui, Str32Lit("Preview"), &g_App.textPreviewScroll, g_App.textWidth, height, 6.0f);
    uiText(ui, sample, &style, 0, height - 12.0f);
    uiEndScroll(ui);
    appDrawBoxes(ui);
    uiEndRow(ui);
}

static u32 appGetAtlasFillCodepoint(u32 glyphInFont)
{
    if (glyphInFont < FILL_IDEOGRAPH_COUNT)
    {
        return FILL_FIRST_IDEOGRAPH + glyphInFont;
    }
    return FILL_FIRST_EXTENSION_IDEOGRAPH + (glyphInFont - FILL_IDEOGRAPH_COUNT);
}

static void appBakeAtlasFillGlyphs(void)
{
    // NOTE: Glyphs skipped in the update before a growth step stay unbaked: a few less don't matter here.
    for (u32 i = 0; i < FILL_GLYPHS_PER_UPDATE && g_App.atlasFillState == AtlasFillState_Baking; i += 1)
    {
        u32 fontIndex = g_App.atlasFillNextGlyph / FILL_FONT_GLYPH_COUNT;
        u32 codepoint = appGetAtlasFillCodepoint(g_App.atlasFillNextGlyph % FILL_FONT_GLYPH_COUNT);
        txtPrewarm(g_App.text, g_App.atlasFillFonts[fontIndex], codepoint, codepoint);
        g_App.atlasFillNextGlyph += 1;
        TextCacheInfo cache = txtGetCacheInfo(g_App.text);
        if (cache.isClosed || g_App.atlasFillNextGlyph == FILL_FONT_COUNT * FILL_FONT_GLYPH_COUNT)
        {
            g_App.atlasFillState = AtlasFillState_Done;
        }
    }
}

// NOTE: FILL_SAMPLE_LENGTH glyphs of the fill from firstGlyphInFont on, as one line of text.
static void appDrawAtlasFillSample(UiContext* ui, TextFont* font, u32 firstGlyphInFont)
{
    u32 codepoints[FILL_SAMPLE_LENGTH];
    for (u32 i = 0; i < FILL_SAMPLE_LENGTH; i += 1)
    {
        codepoints[i] = appGetAtlasFillCodepoint(firstGlyphInFont + i);
    }

    Str32 sample =
    {
        .data = codepoints,
        .size = FILL_SAMPLE_LENGTH,
    };
    TextStyle style =
    {
        .font = font,
        .size = 20.0f,
        .color = DrawColor(225, 227, 232, 255),
    };
    uiText(ui, sample, &style, 0, 28.0f);
}

PrintfFormat(1, 2)
static Str32 appFormatStr32(const char* format, ...)
{
    char buffer[64];
    va_list args;
    va_start(args, format);
    int size = stbsp_vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    Str8 formatted =
    {
        .data = (u8*)buffer,
        .size = (uptr)size,
    };
    return utf8ToStr32(&g_App.frame, formatted);
}

// NOTE: Bakes glyphs until the largest atlas is full, to check the glyph cache on the real renderer.
static void appDrawAtlasFill(UiContext* ui)
{
    appBakeAtlasFillGlyphs();
    TextCacheInfo info = txtGetCacheInfo(g_App.text);
    Str32 glyphCount = appFormatStr32("%u", info.glyphCount);
    Str32 atlasSize = appFormatStr32("%u x %u", info.atlasWidth, info.atlasHeight);
    uiLabelValue(ui, Str32Lit("Glyphs"), glyphCount);
    uiLabelValue(ui, Str32Lit("Atlas size"), atlasSize);
    uiLabelValue(ui, Str32Lit("Glyph cache"), info.isClosed ? Str32Lit("closed") : Str32Lit("open"));

    // NOTE: The first glyphs baked must draw right through every growth step.
    appDrawAtlasFillSample(ui, g_App.atlasFillFonts[0], 0);
    if (info.isClosed)
    {
        // NOTE: The last glyphs of the fill, which it never reached: they must stay empty. Drawn earlier, they would be baked.
        u32 lastFont = FILL_FONT_COUNT - 1;
        appDrawAtlasFillSample(ui, g_App.atlasFillFonts[lastFont], FILL_FONT_GLYPH_COUNT - FILL_SAMPLE_LENGTH);
    }
}

static UiIcon appMakeIcon(UiSprite sprite, f32 size)
{
    static const u32 colors[UiSprite_Count] =
    {
        [UiSprite_Folder] = DrawColor(240, 195, 80, 255),
        [UiSprite_File] = DrawColor(225, 228, 235, 255),
        [UiSprite_Cloud] = DrawColor(110, 170, 240, 255),
        [UiSprite_Arrows] = DrawColor(90, 200, 120, 255),
        [UiSprite_Maximize] = DrawColor(225, 227, 232, 255),
        [UiSprite_Close] = DrawColor(225, 227, 232, 255),
    };
    UiIcon icon =
    {
        .sprite = sprite,
        .size = size,
        .color = colors[sprite],
    };
    return icon;
}

// NOTE: Every icon at the sizes that DPI scales and larger icons give, to look at its edges: scripts run at scale 1.
static void appDrawIconSizes(UiContext* ui)
{
    static const f32 sizes[] = {10.0f, 20.0f, 30.0f, 40.0f, 80.0f};
    for (u32 i = 0; i < ArrayCount(sizes); i += 1)
    {
        uiPushIndex(ui, i);
        uiBeginRow(ui);
        for (u32 sprite = UiSprite_None + 1; sprite < UiSprite_Circle; sprite += 1)
        {
            uiPushIndex(ui, sprite);
            UiIcon icon = appMakeIcon((UiSprite)sprite, sizes[i]);
            uiIcon(ui, Str32Lit("Sized icon"), icon);
            uiPopId(ui);
        }
        uiEndRow(ui);
        uiPopId(ui);
    }
}

// NOTE: The playground screen uses every widget, so it doubles as the target for UI test scripts.
static void appDrawPlayground(UiContext* ui)
{
    UiIcon folderIcon = appMakeIcon(UiSprite_Folder, APP_ICON_SIZE);
    UiIcon fileIcon = appMakeIcon(UiSprite_File, APP_ICON_SIZE);
    UiIcon cloudIcon = appMakeIcon(UiSprite_Cloud, APP_ICON_SIZE);
    UiIcon arrowsIcon = appMakeIcon(UiSprite_Arrows, APP_ICON_SIZE);

    uiBeginRow(ui);
    b32 isToggleClicked = uiIconButton(ui, Str32Lit("Toggle"), arrowsIcon, 120);
    if (isToggleClicked)
    {
        g_App.isToggled = !g_App.isToggled;
    }
    uiIconButton(ui, Str32Lit("Add folder"), folderIcon, 160);
    uiIconButton(ui, Str32Lit("Options"), cloudIcon, 140);
    b32 isResetClicked = uiButton(ui, Str32Lit("Reset"), 100);
    if (isResetClicked)
    {
        g_App.sliderValue = 50.0f;
        g_App.choiceIndex = 0;
    }
    uiIcon(ui, Str32Lit("Status"), g_App.isToggled ? arrowsIcon : fileIcon);
    if (g_App.atlasFillState != AtlasFillState_NotStarted)
    {
        uiDisabledButton(ui, Str32Lit("Fill atlas"), 120);
    }
    else
    {
        b32 isFillClicked = uiButton(ui, Str32Lit("Fill atlas"), 120);
        if (isFillClicked)
        {
            b32 hasFillFonts = appLoadAtlasFillFonts();
            g_App.atlasFillState = hasFillFonts ? AtlasFillState_Baking : AtlasFillState_NoFonts;
        }
    }
    uiEndRow(ui);

    if (g_App.atlasFillState == AtlasFillState_Baking || g_App.atlasFillState == AtlasFillState_Done)
    {
        appDrawAtlasFill(ui);
    }

    UiItem choices[] =
    {
        {.label = Str32Lit("Local disk"), .icon = folderIcon},
        {.label = Str32Lit("Cloud"), .icon = cloudIcon},
        {.label = Str32Lit("Backup archive"), .icon = fileIcon},
        {.label = Str32Lit("Missing icon"), .icon.size = 16.0f},
    };
    uiBeginRow(ui);
    uiDropdown(ui, Str32Lit("Choice"), choices, ArrayCount(choices), &g_App.choiceIndex, 220);
    uiSlider(ui, Str32Lit("Slider"), &g_App.sliderValue, 0.0f, 100.0f, 260);
    uiCheckbox(ui, Str32Lit("Checked"), &g_App.isChecked, 110);
    uiProgressBar(ui, Str32Lit("Progress"), g_App.sliderValue / 100.0f, 200);
    uiEndRow(ui);

    uiBeginRow(ui);
    appDrawLabel(ui, "Name:", 0.0f, 50);
    uiTextField(ui, Str32Lit("Name"), &g_App.name, 0, 300, 0);
    appDrawLabel(ui, "Secret:", 0.0f, 50);
    uiTextField(ui, Str32Lit("Secret"), &g_App.secret, UiTextFlag_Password, 300, 0);
    uiEndRow(ui);
    uiBeginRow(ui);
    appDrawLabel(ui, "Notes:", 0.0f, 50);
    uiTextField(ui, Str32Lit("Notes"), &g_App.notes, UiTextFlag_Multiline, 662, 64);
    uiEndRow(ui);

    appDrawTextPlayground(ui);

    uiBeginScroll(ui, Str32Lit("Files"), &g_App.filesScroll, 0, 0, 6.0f);
    for (u32 i = 0; i < 30; i += 1)
    {
        uiPushIndex(ui, i);
        uiBeginRow(ui);
        uiIcon(ui, Str32Lit("Kind"), i % 3 == 0 ? folderIcon : fileIcon);
        uiButton(ui, Str32Lit("Open"), 0);
        uiEndRow(ui);
        uiPopId(ui);

        if (i == 9)
        {
            // NOTE: A nested scrollview, to check clipping and that the wheel goes to the innermost one.
            uiBeginScroll(ui, Str32Lit("Limits"), &g_App.limitsScroll, 0, 140, 6.0f);
            for (u32 j = 0; j < ArrayCount(g_App.limitValues); j += 1)
            {
                uiPushIndex(ui, j);
                uiSlider(ui, Str32Lit("Limit"), &g_App.limitValues[j], 0.0f, 10.0f, 0);
                uiPopId(ui);
            }
            uiEndScroll(ui);
        }
    }
    appDrawIconSizes(ui);
    uiEndScroll(ui);
}

b32 appIsModalOpen(void)
{
    return 0;
}

b32 appUpdate(SysInput* input, f32 deltaSeconds)
{
    (void)deltaSeconds;
    appLogInput(input);
    // NOTE: A copy, so a script can replace the mouse and press keys for this update only.
    SysInput frameInput = *input;
    b32 isScriptRunning = srunBeginUpdate(&g_App.runner, g_App.ui, &frameInput);

    // NOTE: The UI keeps its own clipboard. A script run leaves the OS one alone, so tests use only the UI's.
    b32 wantsPaste = !g_App.runner.script && uiWantsPaste(g_App.ui, &frameInput);
    if (wantsPaste)
    {
        // NOTE: Busy, or too big for the frame stack: the UI's clipboard stays as it was.
        Str8 clipboard = {0};
        b32 isClipboardRead = sysGetClipboardText(&g_App.frame, &clipboard);
        if (isClipboardRead)
        {
            Str32 converted = utf8ToStr32(&g_App.frame, clipboard);
            if (clipboard.size == 0 || converted.size > 0)
            {
                uiSetClipboard(g_App.ui, converted);
            }
        }
    }

    uiBegin(g_App.ui, &frameInput, &g_App.list);
    appDrawPlayground(g_App.ui);
    b32 hasChanged = uiEnd(g_App.ui);

    Str32 copied = uiGetCopiedText(g_App.ui);
    if (!g_App.runner.script && copied.size)
    {
        Str8 copiedUtf8 = utf8FromStr32(&g_App.frame, copied);
        sysSetClipboardText(copiedUtf8);
    }

    srunEndUpdate(&g_App.runner, &g_App.frame);
    sysRecordAppStats(&g_App.permanent, &g_App.frame, 0, g_App.ui, &g_App.list);
    MemoryStackMark frameStart = {0};
    mmStackRewind(&g_App.frame, frameStart);
    return hasChanged || isScriptRunning || g_App.atlasFillState == AtlasFillState_Baking;
}

void appRender(void)
{
    rSubmit(&g_App.list);
    srunEndRender(&g_App.runner, &g_App.frame);
}

#undef MM_SCOPE_NAME
