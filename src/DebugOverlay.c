#define MM_SCOPE_NAME "Debug overlay"

#include "DebugOverlay.h"
#include "ProggyFont.h"
#include "UiInternal.h"
#include "Utf8.h"

#include <stdarg.h>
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

// NOTE: Default window and content measurements are in 96-DPI units.
#define OVL_WINDOW_WIDTH 520.0f
#define OVL_WINDOW_HEIGHT 720.0f
// NOTE: A gap this long between frames (minimized, idle) starts a new FPS sample.
#define OVL_MAX_FRAME_GAP_SECONDS 0.25
#define OVL_FPS_SAMPLE_SECONDS 0.5
#define OVL_TEXT_SIZE 16.0f
#define OVL_LABEL_HEIGHT 20.0f
#define OVL_STATS_PADDING 20.0f
#define OVL_STACK_PADDING 12.0f
#define OVL_STACK_HEADER_HEIGHT 80.0f
#define OVL_STACK_LABEL_WIDTH 48.0f
#define OVL_SECTION_GAP 4.0f
// NOTE: The tree starts with just over half of the splitter height.
#define OVL_HIERARCHY_FRACTION 0.52f
#define OVL_DETAILS_PADDING 16.0f
// NOTE: The texture list starts with this share of the splitter height, the preview below it.
#define OVL_TEXTURE_LIST_FRACTION 0.4f
#define OVL_CHECKER_CELL_SIZE 8.0f
// NOTE: Cells grow past OVL_CHECKER_CELL_SIZE so a maximized window's checkerboard stays a small part of the draw list.
#define OVL_MAX_CHECKER_CELLS_PER_SIDE 48
// NOTE: Keep the treemap at the same share of the window as it has at the default width.
#define OVL_MAP_WIDTH_RATIO (270.0f / OVL_WINDOW_WIDTH)
// NOTE: Show only the largest scopes in the detail column.
#define OVL_LARGEST_SCOPE_COUNT 6
#define OVL_LABEL_INSET 3.0f
// NOTE: Tile cutoff and gaps are device pixels so subpixel tiles cannot become hit targets.
#define OVL_MIN_TILE_PIXELS 3
#define OVL_TILE_GAP 1
// NOTE: Hover border and tooltip measurements scale with DPI. The offset keeps the tooltip off the pointer.
#define OVL_HOVER_BORDER 2.0f
#define OVL_TOOLTIP_PADDING 5.0f
#define OVL_TOOLTIP_OFFSET 14.0f
// NOTE: Tracking has fixed capacity for concurrent stacks and live marks per stack.
#define OVL_MAX_STACKS 8
#define OVL_MAX_MARKS 64

typedef struct OvlTile
{
    const char* name;
    uptr bytes;
    DrawRect rect;
    u32 color;
    b32 isUntracked;
} OvlTile;

// NOTE: A scope starts at a mark and runs to the next mark or the stack's end.
typedef struct OvlMark
{
    const char* subsystem;
    const char* name;
    uptr used;
} OvlMark;

// NOTE: Marks in increasing used, one per position.
typedef struct OvlStackMarks
{
    const MemoryStack* stack;
    u32 count;
    OvlMark marks[OVL_MAX_MARKS];
} OvlStackMarks;

typedef struct OvlAppStats
{
    const MemoryStack* permanent;
    uptr frameUsed; // NOTE: Before the update's rewind.
    uptr frameCommitted;
    const MemoryStack* transferStack; // NOTE: 0 in an app without transfers.
    UiContext* ui;
    const DrawList* list;
} OvlAppStats;

typedef struct OvlScope
{
    const char* subsystem;
    const char* name;
    uptr bytes;
} OvlScope;

typedef enum OvlTab
{
    OvlTab_Stats,
    OvlTab_Memory,
    OvlTab_Ui,
    OvlTab_Textures,
    OvlTab_Count
} OvlTab;

// NOTE: The stack picker's entries. The last one is left out in an app without transfers.
typedef enum OvlStack
{
    OvlStack_Permanent,
    OvlStack_Frame,
    OvlStack_Transfers,
    OvlStack_Count
} OvlStack;

typedef struct OverlayState
{
    MemoryStack permanent;
    MemoryStack frame;
    UiContext* ui;
    TextFont* font;
    DrawList* list;
    SysInput layoutInput;
    b32 isShown;
    UiWindow window;
    u32 tab;
    u32 pickedStack; // NOTE: An OvlStack.
    OvlScope scope;
    u32 selectedWidgetId;
    u32 collapsedIds[UI_MAX_WIDGETS];
    u32 collapsedCount;
    b32 isRootCollapsed;
    UiScroll treeScroll;
    f32 splitFraction;
    u32 selectedTexture;
    b32 isTextureSelected;
    UiScroll textureListScroll;
    f32 textureSplitFraction;
    b32 useImprovedDistanceFields; // NOTE: The renderer's switch, kept in step with it.
    b32 isMouseCaptured;
    b32 isAppMouseCaptured;
    b32 isUiScriptRunning;
    f64 sampleStartSeconds;
    u32 sampleFrameCount;
    f64 fps;
    f64 lastRenderSeconds;

    // NOTE: Once the platform installs the memory hooks, marks arrive from every stack in the process.
    // The overlay excludes its own stacks, including scratch stacks backed by its permanent or frame memory.
    OvlStackMarks trackedStacks[OVL_MAX_STACKS];
    OvlAppStats app;
    OvlStackMarks frameMarks; // NOTE: The app's frame stack marks before its rewind.
} OverlayState;

static OverlayState g_Overlay;

static void ovlDiscardRewoundStackMarks(OvlStackMarks* stackMarks, uptr stackOffset)
{
    while (stackMarks->count && stackMarks->marks[stackMarks->count - 1].used >= stackOffset)
    {
        stackMarks->count -= 1;
    }
}

static void ovlRecordStackMark(OvlStackMarks* stackMarks, const char* subsystem, const char* scopeName, uptr stackOffset)
{
    // NOTE: A mark at the same offset replaces the previous scope because it never acquired any bytes.
    ovlDiscardRewoundStackMarks(stackMarks, stackOffset);
    if (stackMarks->count < OVL_MAX_MARKS)
    {
        OvlMark mark =
        {
            .subsystem = subsystem,
            .name = scopeName,
            .used = stackOffset,
        };
        stackMarks->marks[stackMarks->count] = mark;
        stackMarks->count += 1;
    }
}

static OvlStackMarks* ovlFindTrackedStack(const MemoryStack* stack)
{
    for (u32 stackIndex = 0; stackIndex < OVL_MAX_STACKS; stackIndex += 1)
    {
        if (g_Overlay.trackedStacks[stackIndex].stack == stack)
        {
            return &g_Overlay.trackedStacks[stackIndex];
        }
    }
    return 0;
}

static b32 ovlOwnsMemoryStack(const MemoryStack* stack)
{
    uptr memoryAddress = (uptr)stack->memory;
    // NOTE: Unsigned subtraction tests buffer membership without comparing unrelated pointers.
    return stack == &g_Overlay.permanent || stack == &g_Overlay.frame ||
        memoryAddress - (uptr)g_Overlay.permanent.memory < g_Overlay.permanent.size ||
        memoryAddress - (uptr)g_Overlay.frame.memory < g_Overlay.frame.size;
}

void ovlTrackMemoryStackMark(const MemoryStack* stack, const char* subsystem, const char* scopeName, uptr stackOffset)
{
    if (ovlOwnsMemoryStack(stack))
    {
        return;
    }

    OvlStackMarks* stackMarks = ovlFindTrackedStack(stack);
    if (!stackMarks)
    {
        // NOTE: A stack beyond the tracking capacity stays out of the treemap.
        stackMarks = ovlFindTrackedStack(0);
        if (!stackMarks)
        {
            return;
        }
        stackMarks->stack = stack;
    }

    ovlRecordStackMark(stackMarks, subsystem, scopeName, stackOffset);
}

void ovlTrackMemoryStackRewind(const MemoryStack* stack, uptr stackOffset)
{
    OvlStackMarks* stackMarks = stack ? ovlFindTrackedStack(stack) : 0;
    if (stackMarks)
    {
        ovlDiscardRewoundStackMarks(stackMarks, stackOffset);

        // NOTE: A stack with no marks left frees its slot, so short-lived stacks don't use them up.
        if (!stackMarks->count)
        {
            stackMarks->stack = 0;
        }
    }
}

void ovlRecordAppStats(const MemoryStack* permanent, const MemoryStack* frame, const MemoryStack* transferStack, UiContext* ui,
    const DrawList* list)
{
    OvlAppStats app =
    {
        .permanent = permanent,
        .frameUsed = frame->used,
        .frameCommitted = frame->committed,
        .transferStack = transferStack,
        .ui = ui,
        .list = list,
    };
    g_Overlay.app = app;
    OvlStackMarks* marks = ovlFindTrackedStack(frame);
    OvlStackMarks none = {0};
    g_Overlay.frameMarks = marks ? *marks : none;
}

b32 ovlInit(void)
{
    g_Overlay.window.width = OVL_WINDOW_WIDTH;
    g_Overlay.window.height = OVL_WINDOW_HEIGHT;
    g_Overlay.splitFraction = OVL_HIERARCHY_FRACTION;
    g_Overlay.textureSplitFraction = OVL_TEXTURE_LIST_FRACTION;
    g_Overlay.useImprovedDistanceFields = 1;
    g_Overlay.permanent = mmStackReserve(Megabytes(32));
    g_Overlay.frame = mmStackReserve(Megabytes(1));
    mmStackGetMarkNamed(&g_Overlay.permanent, "draw list");
    g_Overlay.list = mmStackPush(&g_Overlay.permanent, sizeof(DrawList));
    // NOTE: A failed init keeps its stacks: it runs once, and they are only reserved address space.
    if (!g_Overlay.list)
    {
        return 0;
    }

    TextContext* text = txtCreate(&g_Overlay.permanent);
    // NOTE: txtAddFont retains the bytes, and Str8's data pointer is mutable.
    Str8 fontBytes =
    {
        .data = (u8*)g_ProggyFont,
        .size = sizeof(g_ProggyFont),
    };
    g_Overlay.font = text ? txtAddFont(text, fontBytes, &g_Overlay.permanent, &g_Overlay.frame) : 0;
    if (!g_Overlay.font)
    {
        return 0;
    }

    txtPrewarm(text, g_Overlay.font, ' ', '~');
    g_Overlay.ui = uiCreate(&g_Overlay.permanent, text, g_Overlay.font);
    return g_Overlay.ui != 0;
}

UiContext* ovlOpenForUiScript(void)
{
    g_Overlay.isUiScriptRunning = 1;
    g_Overlay.isShown = 1;
    return g_Overlay.ui;
}

b32 ovlUpdate(SysInput* input, f32 deltaSeconds)
{
    (void)deltaSeconds;
    UiContext* ui = g_Overlay.ui;
    if (!ui)
    {
        return 0;
    }

    if (sysGetKeyPressed(input, Key_F1))
    {
        g_Overlay.isShown = !g_Overlay.isShown;
        g_Overlay.sampleStartSeconds = sysGetSeconds();
        g_Overlay.sampleFrameCount = 0;
        g_Overlay.fps = 0.0;
        ui->activeId = 0;
        ui->popup.ownerId = 0;
        ui->wheelTargetId = 0;
    }

    g_Overlay.layoutInput = *input;
    const UiWidget* window = uidbgFindWidget(ui, uiHash(Str32Lit("Debug overlay"), 0));

    Vector2 mouse = input->mouse;
    b32 isOverWindow = window && mouse.x >= window->rect.x && mouse.x < window->rect.x + window->rect.w &&
        mouse.y >= window->rect.y && mouse.y < window->rect.y + window->rect.h;
    b32 isOverOverlay = g_Overlay.isShown && (isOverWindow || ui->popup.ownerId);

    ButtonState leftButton = input->mouseButtons[MouseButton_Left];
    if (leftButton.pressCount)
    {
        g_Overlay.isMouseCaptured = isOverOverlay || (g_Overlay.isShown && !window);
        g_Overlay.isAppMouseCaptured = !g_Overlay.isMouseCaptured;
    }
    if (!g_Overlay.isAppMouseCaptured && (isOverOverlay || g_Overlay.isMouseCaptured || g_Overlay.isUiScriptRunning))
    {
        input->mouse.x = -1.0f;
        input->mouse.y = -1.0f;
        input->isMouseInWindow = 0;
        memset(input->mouseButtons, 0, sizeof(input->mouseButtons));
        input->wheel = 0.0f;
        input->wheelX = 0.0f;
    }
    if (g_Overlay.isAppMouseCaptured)
    {
        g_Overlay.layoutInput.mouse.x = -1.0f;
        g_Overlay.layoutInput.mouse.y = -1.0f;
        g_Overlay.layoutInput.isMouseInWindow = 0;
        memset(g_Overlay.layoutInput.mouseButtons, 0, sizeof(g_Overlay.layoutInput.mouseButtons));
        g_Overlay.layoutInput.wheel = 0.0f;
    }

    if (!leftButton.isDown)
    {
        g_Overlay.isMouseCaptured = 0;
        g_Overlay.isAppMouseCaptured = 0;
    }
    return g_Overlay.isShown;
}

static void ovlPrintSize(char* buffer, i32 capacity, uptr size)
{
    if (size >= Megabytes(1))
    {
        stbsp_snprintf(buffer, capacity, "%.1f MB", (f64)size / Megabytes(1));
    }
    else if (size >= Kilobytes(1))
    {
        stbsp_snprintf(buffer, capacity, "%.1f KB", (f64)size / Kilobytes(1));
    }
    else
    {
        stbsp_snprintf(buffer, capacity, "%llu B", (unsigned long long)size);
    }
}

// NOTE: text is what stbsp_snprintf wrote, cut to its buffer.
static Str32 ovlConvertAsciiText(MemoryStack* stack, const char* text)
{
    Str8 utf8 =
    {
        .data = (u8*)text,
        .size = strlen(text),
    };
    return utf8ToStr32(stack, utf8);
}

static Str32 ovlFormat(const char* format, ...)
{
    char buffer[256];
    va_list arguments;
    va_start(arguments, format);
    stbsp_vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    return ovlConvertAsciiText(&g_Overlay.frame, buffer);
}

static Str32 ovlFormatSize(uptr bytes)
{
    char buffer[32];
    ovlPrintSize(buffer, sizeof(buffer), bytes);
    return ovlConvertAsciiText(&g_Overlay.frame, buffer);
}

static Str32 ovlFormatSizePair(uptr used, uptr committed)
{
    char usedText[32];
    char committedText[32];
    ovlPrintSize(usedText, sizeof(usedText), used);
    ovlPrintSize(committedText, sizeof(committedText), committed);
    return ovlFormat("%s / %s", usedText, committedText);
}

static const TextStyle g_OverlayTextStyle =
{
    .size = OVL_TEXT_SIZE,
    .color = DrawColor(225, 227, 232, 255),
    .valign = TextVAlign_Center,
};

static void ovlLabel(UiContext* ui, Str32 label, f32 width)
{
    TextStyle style = g_OverlayTextStyle;
    style.font = g_Overlay.font;
    uiText(ui, label, &style, width, OVL_LABEL_HEIGHT);
}

static void ovlDrawStats(UiContext* ui, OvlAppStats stats, f64 fps)
{
    f64 frameMs = fps > 0.0 ? 1000.0 / fps : 0.0;
    u32 widgetCount = stats.ui && stats.ui->last ? stats.ui->last->count : 0;
    uiBeginRegion(ui, 0.0f, 0.0f, OVL_STATS_PADDING);
    ovlLabel(ui, Str32Lit("FRAME"), 0.0f);
    Str32 fpsText = ovlFormat("%.0f", fps);
    uiLabelValue(ui, Str32Lit("FPS"), fpsText);
    Str32 frameTimeText = ovlFormat("%.1f ms", frameMs);
    uiLabelValue(ui, Str32Lit("Frame time"), frameTimeText);

    uiReserveLayoutRect(ui, 0.0f, OVL_SECTION_GAP);
    ovlLabel(ui, Str32Lit("RENDER"), 0.0f);
    Str32 drawCallsText = ovlFormat("%u", stats.list->commandCount);
    uiLabelValue(ui, Str32Lit("Draw calls"), drawCallsText);

    Str32 verticesText = ovlFormat("%u", stats.list->vertexCount);
    uiLabelValue(ui, Str32Lit("Vertices"), verticesText);
    Str32 trianglesText = ovlFormat("%u", stats.list->indexCount / 3);
    uiLabelValue(ui, Str32Lit("Triangles"), trianglesText);
    if (uiCheckbox(ui, Str32Lit("Improved SDF edges"), &g_Overlay.useImprovedDistanceFields, 0.0f))
    {
        rSetImprovedDistanceFields(g_Overlay.useImprovedDistanceFields);
    }

    uiReserveLayoutRect(ui, 0.0f, OVL_SECTION_GAP);
    ovlLabel(ui, Str32Lit("UI"), 0.0f);
    Str32 widgetsText = ovlFormat("%u", widgetCount);
    uiLabelValue(ui, Str32Lit("Widgets"), widgetsText);

    uiReserveLayoutRect(ui, 0.0f, OVL_SECTION_GAP);
    ovlLabel(ui, Str32Lit("MEMORY"), 0.0f);
    Str32 permanentText = ovlFormatSizePair(stats.permanent->used, stats.permanent->committed);
    uiLabelValue(ui, Str32Lit("Permanent used / committed"), permanentText);
    Str32 frameText = ovlFormatSizePair(stats.frameUsed, stats.frameCommitted);
    uiLabelValue(ui, Str32Lit("Frame used / committed"), frameText);

    if (stats.transferStack)
    {
        Str32 transfersText = ovlFormatSizePair(stats.transferStack->used, stats.transferStack->committed);
        uiLabelValue(ui, Str32Lit("Transfers used / committed"), transfersText);
    }

    uiEndRegion(ui);
}

// NOTE: Hash the tile name so the same scope keeps its color as the treemap changes.
static u32 ovlPickTreemapTileColor(const char* tileName)
{
    static const u32 colors[] =
    {
        DrawColor(68, 123, 170, 255),
        DrawColor(80, 146, 104, 255),
        DrawColor(157, 101, 150, 255),
        DrawColor(169, 115, 64, 255),
        DrawColor(66, 142, 147, 255),
        DrawColor(140, 132, 70, 255),
    };

    u32 hash = 2166136261u;
    for (const char* character = tileName; *character; character += 1)
    {
        hash = (hash ^ (u8)*character) * 16777619u;
    }
    return colors[hash % ArrayCount(colors)];
}

static void ovlAddTileBytes(OvlTile* tiles, u32* count, const char* name, uptr bytes)
{
    for (u32 index = 0; index < *count; index += 1)
    {
        if (strcmp(tiles[index].name, name) == 0)
        {
            tiles[index].bytes += bytes;
            return;
        }
    }

    u32 color = ovlPickTreemapTileColor(name);
    OvlTile tile =
    {
        .name = name,
        .bytes = bytes,
        .color = color,
    };
    tiles[*count] = tile;
    *count += 1;
}

// NOTE: Omit tiles too small to draw, retaining their share of the available space.
static u32 ovlPlaceTiles(OvlTile* tiles, u32 count, uptr total, DrawRect rect)
{
    i32 width = rect.x1 - rect.x0;
    i32 height = rect.y1 - rect.y0;
    if (!total || width < OVL_MIN_TILE_PIXELS || height < OVL_MIN_TILE_PIXELS)
    {
        return 0;
    }

    b32 isHorizontal = width >= height;
    i32 span = isHorizontal ? width : height;
    uptr endBytes = 0;
    i32 start = 0;
    u32 visibleCount = 0;
    for (u32 index = 0; index < count; index += 1)
    {
        OvlTile tile = tiles[index];
        endBytes += tile.bytes;
        i32 end = (i32)((f64)span * (f64)endBytes / (f64)total + 0.5);
        if (end - start >= OVL_MIN_TILE_PIXELS)
        {
            tile.rect = rect;
            if (isHorizontal)
            {
                tile.rect.x0 = rect.x0 + start;
                tile.rect.x1 = rect.x0 + end;
            }
            else
            {
                tile.rect.y0 = rect.y0 + start;
                tile.rect.y1 = rect.y0 + end;
            }
            tiles[visibleCount] = tile;
            visibleCount += 1;
        }
        start = end;
    }
    return visibleCount;
}

static uptr ovlGetMarkEnd(const OvlStackMarks* marks, u32 nextIndex, uptr used)
{
    uptr end = nextIndex < marks->count ? marks->marks[nextIndex].used : used;
    return end < used ? end : used;
}

static u32 ovlLayoutSubsystems(const OvlStackMarks* marks, uptr used, DrawRect rect, OvlTile* tiles)
{
    uptr untracked = ovlGetMarkEnd(marks, 0, used);
    if (untracked)
    {
        OvlTile tile =
        {
            .name = "untracked",
            .bytes = untracked,
            .color = DrawColor(78, 82, 91, 255),
            .isUntracked = 1,
        };
        tiles[0] = tile;
    }
    u32 firstSubsystem = untracked ? 1 : 0;
    u32 subsystemCount = 0;
    for (u32 index = 0; index < marks->count; index += 1)
    {
        const OvlMark* mark = &marks->marks[index];
        uptr end = ovlGetMarkEnd(marks, index + 1, used);
        if (end > mark->used)
        {
            ovlAddTileBytes(tiles + firstSubsystem, &subsystemCount, mark->subsystem, end - mark->used);
        }
    }
    return ovlPlaceTiles(tiles, firstSubsystem + subsystemCount, used, rect);
}

static u32 ovlLayoutScopes(const OvlStackMarks* marks, uptr used, const OvlTile* parent, DrawRect rect, OvlTile* tiles)
{
    u32 count = 0;
    for (u32 index = 0; index < marks->count; index += 1)
    {
        const OvlMark* mark = &marks->marks[index];
        uptr end = ovlGetMarkEnd(marks, index + 1, used);
        if (end > mark->used && strcmp(mark->subsystem, parent->name) == 0)
        {
            const char* name = mark->name ? mark->name : "uncategorized";
            ovlAddTileBytes(tiles, &count, name, end - mark->used);
        }
    }
    return ovlPlaceTiles(tiles, count, parent->bytes, rect);
}

static DrawRect ovlGetTileFillRect(const OvlTile* tile)
{
    DrawRect rect = tile->rect;
    rect.x1 -= OVL_TILE_GAP;
    rect.y1 -= OVL_TILE_GAP;
    return rect;
}

static const OvlTile* ovlFindTileAt(const OvlTile* tiles, u32 count, Vector2 mouse)
{
    for (u32 i = 0; i < count; i += 1)
    {
        const OvlTile* tile = &tiles[i];
        DrawRect rect = ovlGetTileFillRect(tile);
        if (mouse.x >= (f32)rect.x0 && mouse.x < (f32)rect.x1 &&
            mouse.y >= (f32)rect.y0 && mouse.y < (f32)rect.y1)
        {
            return tile;
        }
    }
    return 0;
}

// NOTE: The whole texture over rect, times color.
static void ovlDrawQuad(DrawList* list, DrawRect rect, DrawRect clip, u32 texture, u32 color)
{
    DrawVertex vertices[] =
    {
        {
            .position =
            {
                .x = (f32)rect.x0,
                .y = (f32)rect.y0,
            },
            .uv =
            {
                .x = 0.0f,
                .y = 0.0f,
            },
            .color = color,
        },
        {
            .position =
            {
                .x = (f32)rect.x1,
                .y = (f32)rect.y0,
            },
            .uv =
            {
                .x = 1.0f,
                .y = 0.0f,
            },
            .color = color,
        },
        {
            .position =
            {
                .x = (f32)rect.x1,
                .y = (f32)rect.y1,
            },
            .uv =
            {
                .x = 1.0f,
                .y = 1.0f,
            },
            .color = color,
        },
        {
            .position =
            {
                .x = (f32)rect.x0,
                .y = (f32)rect.y1,
            },
            .uv =
            {
                .x = 0.0f,
                .y = 1.0f,
            },
            .color = color,
        },
    };
    const u32 indices[] = {0, 1, 2, 0, 2, 3};
    rListSetState(list, clip, texture, DrawShader_Textured);
    rListPush(list, vertices, ArrayCount(vertices), indices, ArrayCount(indices));
}

static void ovlFill(DrawList* list, DrawRect rect, DrawRect clip, u32 color)
{
    ovlDrawQuad(list, rect, clip, RENDER_WHITE_TEXTURE, color);
}

static void ovlDrawLabel(UiContext* ui, DrawList* list, const TextStyle* style, DrawRect rect, Str32 label)
{
    DrawRect bounds = ui->clips[ui->clipCount - 1];
    DrawRect clip =
    {
        .x0 = iMax(rect.x0, bounds.x0),
        .y0 = iMax(rect.y0, bounds.y0),
        .x1 = iMin(rect.x1, bounds.x1),
        .y1 = iMin(rect.y1, bounds.y1),
    };
    if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1)
    {
        return;
    }
    f32 x = (f32)rect.x0 + OVL_LABEL_INSET * ui->scale;
    TextBox box =
    {
        .x = x,
        .y = (f32)rect.y0,
        .w = (f32)rect.x1 - x,
        .h = (f32)(rect.y1 - rect.y0),
        .maxLineCount = 1,
        .shouldTruncateToFit = 1,
    };
    txtDraw(ui->text, list, clip, label, style, box);
}

// NOTE: "name (size)", drawn in the tile's top row.
static Str32 ovlFormatTileLabel(MemoryStack* stack, const OvlTile* tile)
{
    char size[32];
    char text[128];
    ovlPrintSize(size, sizeof(size), tile->bytes);
    stbsp_snprintf(text, sizeof(text), "%s (%s)", tile->name, size);
    return ovlConvertAsciiText(stack, text);
}

// NOTE: Size first, so a tooltip cut at the window's edge still shows it.
static Str32 ovlFormatTooltip(MemoryStack* stack, const OvlTile* tile, const char* subsystem)
{
    char size[32];
    char text[128];
    ovlPrintSize(size, sizeof(size), tile->bytes);
    if (subsystem)
    {
        stbsp_snprintf(text, sizeof(text), "%s  %s / %s", size, subsystem, tile->name);
    }
    else
    {
        stbsp_snprintf(text, sizeof(text), "%s  %s", size, tile->name);
    }
    return ovlConvertAsciiText(stack, text);
}

static void ovlDrawOutline(DrawList* list, DrawRect rect, DrawRect clip, f32 scale)
{
    i32 thickness = iMax(1, (i32)(OVL_HOVER_BORDER * scale + 0.5f));
    i32 dx = iMin(thickness, rect.x1 - rect.x0);
    i32 dy = iMin(thickness, rect.y1 - rect.y0);
    u32 color = DrawColor(255, 238, 145, 255);
    DrawRect edge = rect;
    edge.y1 = rect.y0 + dy;
    ovlFill(list, edge, clip, color);
    edge = rect;
    edge.y0 = rect.y1 - dy;
    ovlFill(list, edge, clip, color);
    edge = rect;
    edge.x1 = rect.x0 + dx;
    ovlFill(list, edge, clip, color);
    edge.x0 = rect.x1 - dx;
    edge.x1 = rect.x1;
    ovlFill(list, edge, clip, color);
}

static void ovlDrawTooltip(UiContext* ui, DrawList* list, const TextStyle* style, Vector2 mouse, Str32 label)
{
    DrawRect clip = ui->clips[0];
    TextBox box = {0};
    Vector2 size = txtDraw(ui->text, 0, clip, label, style, box);

    i32 padding = (i32)fCeil(OVL_TOOLTIP_PADDING * ui->scale);
    i32 offset = (i32)fCeil(OVL_TOOLTIP_OFFSET * ui->scale);
    i32 width = iMin((i32)fCeil(size.x) + 2 * padding, clip.x1 - clip.x0);
    i32 height = iMin((i32)fCeil(size.y) + 2 * padding, clip.y1 - clip.y0);

    i32 x = (i32)mouse.x + offset;
    i32 y = (i32)mouse.y + offset;
    if (x + width > clip.x1)
    {
        x = (i32)mouse.x - offset - width;
    }
    if (y + height > clip.y1)
    {
        y = (i32)mouse.y - offset - height;
    }
    x = iMax(x, clip.x0);
    y = iMax(y, clip.y0);

    DrawRect rect =
    {
        .x0 = x,
        .y0 = y,
        .x1 = x + width,
        .y1 = y + height,
    };
    ovlFill(list, rect, clip, DrawColor(12, 14, 18, 255));

    box.x = (f32)(x + padding);
    box.y = (f32)(y + padding);
    box.w = size.x;
    box.h = size.y;
    txtDraw(ui->text, list, rect, label, style, box);
}

static void ovlDrawMap(UiContext* ui, const OvlStackMarks* marks, uptr used, Str32* tooltip)
{
    UiRect area = uiReserveLayoutRect(ui, 0.0f, 0.0f);
    b32 isHot;
    b32 isClicked = uiRegisterClickableRect(ui, Str32Lit("Treemap"), area, &isHot);
    DrawRect rect =
    {
        .x0 = (i32)area.x,
        .y0 = (i32)area.y,
        .x1 = (i32)(area.x + area.w),
        .y1 = (i32)(area.y + area.h),
    };
    DrawList* list = ui->list;
    DrawRect clip = ui->clips[ui->clipCount - 1];

    TextStyle style = g_OverlayTextStyle;
    style.font = g_Overlay.font;
    style.scale = ui->scale;
    i32 labelHeight = (i32)(OVL_LABEL_HEIGHT * ui->scale);

    if (!used)
    {
        DrawRect message = rect;
        message.y1 = iMin(rect.y1, rect.y0 + labelHeight);
        ovlDrawLabel(ui, list, &style, message, Str32Lit("Stack is empty"));
        return;
    }

    OvlTile tiles[OVL_MAX_MARKS + 1];
    u32 count = ovlLayoutSubsystems(marks, used, rect, tiles);
    const SysInput* input = ui->input;
    const OvlTile* hoveredTile = isHot ? ovlFindTileAt(tiles, count, input->mouse) : 0;
    for (u32 index = 0; index < count; index += 1)
    {
        const OvlTile* tile = &tiles[index];
        DrawRect fill = ovlGetTileFillRect(tile);
        ovlFill(list, fill, clip, tile->color);

        DrawRect row = fill;
        row.y1 = iMin(row.y1, row.y0 + labelHeight);
        MemoryStackMark labelStart = mmStackGetMark(&g_Overlay.frame);
        Str32 label = ovlFormatTileLabel(&g_Overlay.frame, tile);
        ovlDrawLabel(ui, list, &style, row, label);

        OvlTile children[OVL_MAX_MARKS];
        DrawRect body = fill;
        body.y0 = row.y1;
        u32 childCount = tile->isUntracked ? 0 : ovlLayoutScopes(marks, used, tile, body, children);
        for (u32 childIndex = 0; childIndex < childCount; childIndex += 1)
        {
            const OvlTile* child = &children[childIndex];
            DrawRect childFill = ovlGetTileFillRect(child);
            ovlFill(list, childFill, clip, child->color);

            DrawRect childRow = childFill;
            childRow.y1 = iMin(childRow.y1, childRow.y0 + labelHeight);
            Str32 childLabel = ovlFormatTileLabel(&g_Overlay.frame, child);
            ovlDrawLabel(ui, list, &style, childRow, childLabel);
        }
        mmStackRewind(&g_Overlay.frame, labelStart);

        if (hoveredTile == tile)
        {
            const OvlTile* child = ovlFindTileAt(children, childCount, input->mouse);
            const OvlTile* target = child ? child : tile;
            DrawRect targetFill = ovlGetTileFillRect(target);
            ovlDrawOutline(list, targetFill, clip, ui->scale);
            *tooltip = ovlFormatTooltip(&g_Overlay.frame, target, child ? tile->name : 0);
            if (isClicked)
            {
                OvlScope scope =
                {
                    .subsystem = tile->name,
                    .name = child ? child->name : 0,
                    .bytes = target->bytes,
                };
                g_Overlay.scope = scope;
            }
        }
    }
}

static u32 ovlCollectScopes(const OvlStackMarks* marks, uptr used, OvlScope* scopes)
{
    u32 count = 0;
    uptr untracked = ovlGetMarkEnd(marks, 0, used);
    if (untracked)
    {
        OvlScope scope =
        {
            .subsystem = "untracked",
            .bytes = untracked,
        };
        scopes[count++] = scope;
    }

    for (u32 index = 0; index < marks->count; index += 1)
    {
        const OvlMark* mark = &marks->marks[index];
        uptr end = ovlGetMarkEnd(marks, index + 1, used);
        if (end <= mark->used)
        {
            break;
        }

        const char* name = mark->name ? mark->name : "uncategorized";
        u32 entry = 0;
        while (entry < count && (!scopes[entry].name || strcmp(scopes[entry].name, name) != 0 ||
            strcmp(scopes[entry].subsystem, mark->subsystem) != 0))
        {
            entry += 1;
        }

        if (entry == count)
        {
            OvlScope scope =
            {
                .subsystem = mark->subsystem,
                .name = name,
            };
            scopes[count++] = scope;
        }
        scopes[entry].bytes += end - mark->used;
    }
    return count;
}

static Str32 ovlFormatScopeLabel(OvlScope scope)
{
    if (scope.name)
    {
        return ovlFormat("%s / %s", scope.subsystem, scope.name);
    }
    return ovlConvertAsciiText(&g_Overlay.frame, scope.subsystem);
}

static void ovlDrawMemory(UiContext* ui, OvlAppStats stats, Str32* tooltip)
{
    UiItem stacks[OvlStack_Count] =
    {
        [OvlStack_Permanent] =
        {
            .label = Str32Lit("Permanent"),
        },
        [OvlStack_Frame] =
        {
            .label = Str32Lit("Frame"),
        },
        [OvlStack_Transfers] =
        {
            .label = Str32Lit("Transfers"),
        },
    };
    u32 stackCount = stats.transferStack ? OvlStack_Count : OvlStack_Transfers;

    uiBeginRegion(ui, 0.0f, OVL_STACK_HEADER_HEIGHT, OVL_STACK_PADDING);
    uiBeginRow(ui);
    ovlLabel(ui, Str32Lit("Stack"), OVL_STACK_LABEL_WIDTH);
    if (uiDropdown(ui, Str32Lit("Stack picker"), stacks, stackCount, &g_Overlay.pickedStack, 0.0f))
    {
        OvlScope empty = {0};
        g_Overlay.scope = empty;
    }
    uiEndRow(ui);

    b32 isFrameStack = g_Overlay.pickedStack == OvlStack_Frame;
    const MemoryStack* liveStack = g_Overlay.pickedStack == OvlStack_Transfers ? stats.transferStack : stats.permanent;
    uptr used = isFrameStack ? stats.frameUsed : liveStack->used;
    uptr committed = isFrameStack ? stats.frameCommitted : liveStack->committed;
    OvlStackMarks emptyMarks = {0};
    const OvlStackMarks* marks = isFrameStack ? &g_Overlay.frameMarks : ovlFindTrackedStack(liveStack);
    if (!marks)
    {
        marks = &emptyMarks;
    }

    OvlScope scopes[OVL_MAX_MARKS + 1];
    u32 count = ovlCollectScopes(marks, used, scopes);

    char usedText[32];
    char committedText[32];
    ovlPrintSize(usedText, sizeof(usedText), used);
    ovlPrintSize(committedText, sizeof(committedText), committed);
    Str32 summary = ovlFormat("used %s   committed %s   scopes %u", usedText, committedText, count);
    ovlLabel(ui, summary, 0.0f);
    uiEndRegion(ui);

    uiBeginRow(ui);
    f32 mapWidth = uiGetRemainingLayoutWidth(ui) * OVL_MAP_WIDTH_RATIO;
    uiBeginRegion(ui, mapWidth, 0.0f, 0.0f);
    uiLabelValue(ui, Str32Lit("TREEMAP"), Str32Lit(""));
    ovlDrawMap(ui, marks, used, tooltip);
    uiEndRegion(ui);

    uiBeginRegion(ui, 0.0f, 0.0f, OVL_DETAILS_PADDING);
    ovlLabel(ui, Str32Lit("SELECTED SCOPE"), 0.0f);

    OvlScope scope = g_Overlay.scope;
    scope.bytes = 0;
    for (u32 index = 0; scope.subsystem && index < count; index += 1)
    {
        const OvlScope* current = &scopes[index];
        b32 isSameSubsystem = strcmp(scope.subsystem, current->subsystem) == 0;
        b32 isSameName = !scope.name || (current->name && strcmp(scope.name, current->name) == 0);
        if (isSameSubsystem && isSameName)
        {
            scope.bytes += current->bytes;
        }
    }

    if (scope.bytes)
    {
        Str32 scopeLabel = ovlFormatScopeLabel(scope);
        Str32 scopeSize = ovlFormatSize(scope.bytes);
        Str32 scopeShare = ovlFormat("%.1f%%", 100.0 * (f64)scope.bytes / (f64)used);
        ovlLabel(ui, scopeLabel, 0.0f);
        uiLabelValue(ui, Str32Lit("Size"), scopeSize);
        uiLabelValue(ui, Str32Lit("Of stack"), scopeShare);
    }
    else
    {
        ovlLabel(ui, Str32Lit("Click a tile"), 0.0f);
    }
    ovlLabel(ui, Str32Lit("LARGEST SCOPES"), 0.0f);
    for (u32 entry = 0; entry < count && entry < OVL_LARGEST_SCOPE_COUNT; entry += 1)
    {
        u32 largest = entry;
        for (u32 index = entry + 1; index < count; index += 1)
        {
            if (scopes[index].bytes > scopes[largest].bytes)
            {
                largest = index;
            }
        }

        OvlScope next = scopes[largest];
        scopes[largest] = scopes[entry];
        scopes[entry] = next;
        uiPushIndex(ui, entry);
        Str32 nextLabel = ovlFormatScopeLabel(next);
        Str32 nextSize = ovlFormatSize(next.bytes);
        uiLabelValue(ui, nextLabel, nextSize);
        uiPopId(ui);
    }

    uiEndRegion(ui);
    uiEndRow(ui);
}

typedef struct OvlTreeNode
{
    u32 parentIndex;
    u32 childCount;
    u32 depth;
    u32 collapsedIndex;
    b32 isHidden;
} OvlTreeNode;

static Str32 ovlFormatWidgetDescription(const UiWidget* widget)
{
    const char* typeName = uidbgGetWidgetTypeName(widget->type);
    Str32 type = ovlConvertAsciiText(&g_Overlay.frame, typeName);
    if (!widget->label.size)
    {
        return type;
    }

    uptr length = type.size + 2 + widget->label.size;
    u32* data = mmStackPushAligned(&g_Overlay.frame, length * sizeof(u32), _Alignof(u32));
    if (!data)
    {
        return type;
    }

    memcpy(data, type.data, type.size * sizeof(u32));
    data[type.size] = ' ';
    data[type.size + 1] = ' ';
    memcpy(data + type.size + 2, widget->label.data, widget->label.size * sizeof(u32));

    Str32 result =
    {
        .data = data,
        .size = length,
    };
    return result;
}

static void ovlDrawHierarchy(UiContext* ui, UiContext* app)
{
    const UiFrameWidgets* frame = app ? app->last : 0;
    u32 count = frame ? frame->count : 0;
    OvlTreeNode nodes[UI_MAX_WIDGETS] = {0};
    u32 visibleIndices[UI_MAX_WIDGETS + 1] = {0};
    u32 rowCount = 1;
    u32 selectedIndex = count;
    u32 rootChildCount = 0;
    for (u32 index = 0; index < count; index += 1)
    {
        const UiWidget* widget = &frame->widgets[index];
        OvlTreeNode* node = &nodes[index];
        node->parentIndex = count;
        node->depth = 1;
        node->isHidden = g_Overlay.isRootCollapsed;
        node->collapsedIndex = g_Overlay.collapsedCount;

        if (widget->id == g_Overlay.selectedWidgetId)
        {
            selectedIndex = index;
        }

        for (u32 ancestor = index; ancestor > 0 && widget->parentId; ancestor -= 1)
        {
            u32 parentIndex = ancestor - 1;
            if (frame->widgets[parentIndex].id == widget->parentId)
            {
                node->parentIndex = parentIndex;
                node->depth = nodes[parentIndex].depth + 1;
                node->isHidden |= nodes[parentIndex].isHidden || nodes[parentIndex].collapsedIndex < g_Overlay.collapsedCount;
                nodes[parentIndex].childCount += 1;
                break;
            }
        }
        rootChildCount += node->parentIndex == count;

        for (u32 entry = 0; entry < g_Overlay.collapsedCount; entry += 1)
        {
            if (g_Overlay.collapsedIds[entry] == widget->id)
            {
                node->collapsedIndex = entry;
                break;
            }
        }

        if (!node->isHidden)
        {
            visibleIndices[rowCount++] = index;
        }
    }

    Str32 root = ovlFormat("Root  window %u x %u", ui->input->windowWidth, ui->input->windowHeight);
    uiBeginSplit(ui, Str32Lit("Hierarchy splitter"), &g_Overlay.splitFraction);
    uiLabelValue(ui, Str32Lit("HIERARCHY"), Str32Lit(""));
    uiBeginScroll(ui, Str32Lit("Tree"), &g_Overlay.treeScroll, 0.0f, 0.0f, 0.0f);
    UiList list = uiBeginList(ui, rowCount, UI_TREE_ROW_HEIGHT);
    for (u32 row = list.first; row < list.end; row += 1)
    {
        if (row == 0)
        {
            b32 isExpanded = !g_Overlay.isRootCollapsed;
            b32 isClicked = uiTreeRow(ui, Str32Lit("Root"), root, 0, g_Overlay.selectedWidgetId == 0, &isExpanded);
            if (isClicked)
            {
                g_Overlay.selectedWidgetId = 0;
                selectedIndex = count;
            }
            g_Overlay.isRootCollapsed = !isExpanded;
            continue;
        }

        u32 index = visibleIndices[row];
        OvlTreeNode* node = &nodes[index];
        const UiWidget* widget = &frame->widgets[index];
        Str32 description = ovlFormatWidgetDescription(widget);
        Str32 label = widget->label.size ? widget->label : description;
        b32 isExpanded = node->collapsedIndex == g_Overlay.collapsedCount;
        b32 wasExpanded = isExpanded;

        uiPushIndex(ui, widget->id);
        b32 isClicked = uiTreeRow(ui, label, description, node->depth, selectedIndex == index, node->childCount ? &isExpanded : 0);
        if (isClicked)
        {
            selectedIndex = index;
            g_Overlay.selectedWidgetId = widget->id;
        }
        uiPopId(ui);
        if (isExpanded != wasExpanded)
        {
            if (isExpanded)
            {
                g_Overlay.collapsedCount -= 1;
                g_Overlay.collapsedIds[node->collapsedIndex] = g_Overlay.collapsedIds[g_Overlay.collapsedCount];
            }
            else if (g_Overlay.collapsedCount < ArrayCount(g_Overlay.collapsedIds))
            {
                g_Overlay.collapsedIds[g_Overlay.collapsedCount++] = widget->id;
            }
        }
    }
    uiEndList(ui, list);
    uiEndScroll(ui);
    uiBeginSplitBottomPane(ui);
    uiBeginRegion(ui, 0.0f, 0.0f, OVL_DETAILS_PADDING);
    ovlLabel(ui, Str32Lit("DETAILS"), 0.0f);
    if (selectedIndex < count)
    {
        const UiWidget* widget = &frame->widgets[selectedIndex];
        Str32 description = ovlFormatWidgetDescription(widget);
        Str32 idText = ovlFormat("0x%08X", widget->id);
        UiRect rect = widget->rect;
        Str32 rectText = ovlFormat("%.0f, %.0f  %.0f x %.0f", rect.x, rect.y, rect.w, rect.h);
        Str32 childrenText = ovlFormat("%u", nodes[selectedIndex].childCount);
        const char* hot = widget->flags & UiWidgetFlag_Hot ? "yes" : "no";
        const char* active = widget->flags & UiWidgetFlag_Active ? "yes" : "no";
        Str32 stateText = ovlFormat("hot: %s  active: %s", hot, active);

        ovlLabel(ui, description, 0.0f);
        uiLabelValue(ui, Str32Lit("ID"), idText);
        uiLabelValue(ui, Str32Lit("Rect"), rectText);
        uiLabelValue(ui, Str32Lit("Children"), childrenText);
        uiLabelValue(ui, Str32Lit("State"), stateText);
    }
    else if (!g_Overlay.selectedWidgetId)
    {
        Str32 rootChildrenText = ovlFormat("%u", rootChildCount);
        ovlLabel(ui, root, 0.0f);
        uiLabelValue(ui, Str32Lit("Children"), rootChildrenText);
    }
    else
    {
        ovlLabel(ui, Str32Lit("Widget is no longer drawn"), 0.0f);
    }
    uiEndRegion(ui);
    uiEndRegion(ui);
}

static const char* ovlGetFormatName(RenderFormat format)
{
    return format == RenderFormat_R8 ? "R8" : "RGBA8";
}

static uptr ovlGetTextureSize(const RenderTextureInfo* info)
{
    return (uptr)info->width * info->height * rGetFormatPixelSize(info->format);
}

// NOTE: The whole texture, aspect-fit over a checkerboard that shows its transparent pixels.
static void ovlDrawTexturePreview(UiContext* ui, u32 texture, const RenderTextureInfo* info)
{
    UiRect area = uiReserveLayoutRect(ui, 0.0f, 0.0f);
    DrawRect bounds = ui->clips[ui->clipCount - 1];
    DrawRect areaRect =
    {
        .x0 = (i32)area.x,
        .y0 = (i32)area.y,
        .x1 = (i32)(area.x + area.w),
        .y1 = (i32)(area.y + area.h),
    };
    DrawRect clip =
    {
        .x0 = iMax(areaRect.x0, bounds.x0),
        .y0 = iMax(areaRect.y0, bounds.y0),
        .x1 = iMin(areaRect.x1, bounds.x1),
        .y1 = iMin(areaRect.y1, bounds.y1),
    };
    if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1)
    {
        return;
    }

    i32 longestSide = iMax(areaRect.x1 - areaRect.x0, areaRect.y1 - areaRect.y0);
    i32 smallestCellSize = (longestSide + OVL_MAX_CHECKER_CELLS_PER_SIDE - 1) / OVL_MAX_CHECKER_CELLS_PER_SIDE;
    i32 cellSize = iMax(iMax(1, smallestCellSize), (i32)(OVL_CHECKER_CELL_SIZE * ui->scale));
    for (i32 cellY = areaRect.y0; cellY < areaRect.y1; cellY += cellSize)
    {
        for (i32 cellX = areaRect.x0; cellX < areaRect.x1; cellX += cellSize)
        {
            b32 isDarkCell = ((cellX - areaRect.x0) / cellSize + (cellY - areaRect.y0) / cellSize) % 2 == 0;
            u32 color = isDarkCell ? DrawColor(26, 27, 30, 255) : DrawColor(42, 43, 48, 255);
            DrawRect cell =
            {
                .x0 = cellX,
                .y0 = cellY,
                .x1 = iMin(cellX + cellSize, areaRect.x1),
                .y1 = iMin(cellY + cellSize, areaRect.y1),
            };
            ovlFill(ui->list, cell, clip, color);
        }
    }

    f32 fitScale = fMin(area.w / (f32)info->width, area.h / (f32)info->height);
    // NOTE: At least a pixel, so a 2048 x 1 texture stays visible.
    f32 imageWidth = fMax(1.0f, fFloor((f32)info->width * fitScale));
    f32 imageHeight = fMax(1.0f, fFloor((f32)info->height * fitScale));
    f32 imageX = fFloor(area.x + (area.w - imageWidth) * 0.5f);
    f32 imageY = fFloor(area.y + (area.h - imageHeight) * 0.5f);
    DrawRect image =
    {
        .x0 = (i32)imageX,
        .y0 = (i32)imageY,
        .x1 = (i32)(imageX + imageWidth),
        .y1 = (i32)(imageY + imageHeight),
    };
    ovlDrawQuad(ui->list, image, clip, texture, DrawColor(255, 255, 255, 255));
}

// NOTE: A list of the live textures, and the selected one's details and preview below the splitter.
static void ovlDrawTextures(UiContext* ui)
{
    u32 liveTextures[RENDER_MAX_TEXTURES] = {0};
    u32 liveCount = 0;
    uptr totalSize = 0;
    u32 totalBlockCount = 0;
    for (u32 texture = 0; texture < RENDER_MAX_TEXTURES; texture += 1)
    {
        const RenderTextureInfo* info = rGetTexture(texture);
        if (info)
        {
            liveTextures[liveCount] = texture;
            liveCount += 1;
            totalSize += ovlGetTextureSize(info);
            totalBlockCount += info->blockCount;
        }
    }

    uiBeginSplit(ui, Str32Lit("Textures splitter"), &g_Overlay.textureSplitFraction);
    char totalSizeText[32];
    ovlPrintSize(totalSizeText, sizeof(totalSizeText), totalSize);
    Str32 summary = ovlFormat("%u live   %s in %u blocks", liveCount, totalSizeText, totalBlockCount);
    uiLabelValue(ui, Str32Lit("TEXTURES"), summary);

    uiBeginScroll(ui, Str32Lit("Texture list"), &g_Overlay.textureListScroll, 0.0f, 0.0f, 0.0f);
    UiList list = uiBeginList(ui, liveCount, UI_TREE_ROW_HEIGHT);
    for (u32 row = list.first; row < list.end; row += 1)
    {
        u32 texture = liveTextures[row];
        const RenderTextureInfo* info = rGetTexture(texture);
        uptr textureSize = ovlGetTextureSize(info);
        char sizeText[32];
        ovlPrintSize(sizeText, sizeof(sizeText), textureSize);
        char dimensionsText[32];
        stbsp_snprintf(dimensionsText, sizeof(dimensionsText), "%u x %u", info->width, info->height);
        const char* formatName = ovlGetFormatName(info->format);
        Str32 description = ovlFormat("%-3u %-16s %-12s %-6s %s", texture, info->name, dimensionsText,
            formatName, sizeText);

        Str32 label = ovlConvertAsciiText(&g_Overlay.frame, info->name);
        b32 isSelected = g_Overlay.isTextureSelected && g_Overlay.selectedTexture == texture;
        uiPushIndex(ui, texture);
        b32 isClicked = uiTreeRow(ui, label, description, 0, isSelected, 0);
        if (isClicked)
        {
            g_Overlay.selectedTexture = texture;
            g_Overlay.isTextureSelected = 1;
        }
        uiPopId(ui);
    }
    uiEndList(ui, list);
    uiEndScroll(ui);

    uiBeginSplitBottomPane(ui);
    uiBeginRegion(ui, 0.0f, 0.0f, OVL_DETAILS_PADDING);
    ovlLabel(ui, Str32Lit("DETAILS"), 0.0f);
    if (g_Overlay.isTextureSelected)
    {
        const RenderTextureInfo* info = rGetTexture(g_Overlay.selectedTexture);
        if (info)
        {
            Str32 title = ovlFormat("%s  (slot %u)", info->name, g_Overlay.selectedTexture);
            Str32 dimensions = ovlFormat("%u x %u", info->width, info->height);
            const char* formatName = ovlGetFormatName(info->format);
            Str32 format = ovlConvertAsciiText(&g_Overlay.frame, formatName);
            uptr textureSize = ovlGetTextureSize(info);
            Str32 textureSizeText = ovlFormatSize(textureSize);
            Str32 allocatedSizeText = ovlFormatSize(info->allocatedSize);
            Str32 blockCountText = ovlFormat("%u", info->blockCount);

            ovlLabel(ui, title, 0.0f);
            uiLabelValue(ui, Str32Lit("Size"), dimensions);
            uiLabelValue(ui, Str32Lit("Format"), format);
            uiLabelValue(ui, Str32Lit("Bytes"), textureSizeText);
            uiLabelValue(ui, Str32Lit("Allocated"), allocatedSizeText);
            uiLabelValue(ui, Str32Lit("Blocks"), blockCountText);
            ovlDrawTexturePreview(ui, g_Overlay.selectedTexture, info);
        }
        else
        {
            ovlLabel(ui, Str32Lit("Texture was destroyed"), 0.0f);
        }
    }
    uiEndRegion(ui);
    uiEndRegion(ui);
}

void ovlBuild(void)
{
    OvlAppStats stats = g_Overlay.app;
    if (!g_Overlay.ui || !stats.permanent || (!g_Overlay.isShown && !g_Overlay.isUiScriptRunning))
    {
        return;
    }

    MemoryStackMark frameStart = mmStackGetMark(&g_Overlay.frame);
    UiContext* ui = g_Overlay.ui;
    uiBegin(ui, &g_Overlay.layoutInput, g_Overlay.list);
    if (g_Overlay.isShown)
    {
        uiBeginWindow(ui, Str32Lit("Debug overlay"), &g_Overlay.window, &g_Overlay.isShown);
        Str32 tabs[] = {Str32Lit("Stats"), Str32Lit("Memory"), Str32Lit("UI"), Str32Lit("Textures")};
        uiTabs(ui, tabs, ArrayCount(tabs), &g_Overlay.tab);

        Str32 tooltip = {0};

        if (g_Overlay.tab == OvlTab_Stats)
        {
            ovlDrawStats(ui, stats, g_Overlay.fps);
        }
        else if (g_Overlay.tab == OvlTab_Memory)
        {
            ovlDrawMemory(ui, stats, &tooltip);
        }
        else if (g_Overlay.tab == OvlTab_Ui)
        {
            ovlDrawHierarchy(ui, stats.ui);
        }
        else
        {
            ovlDrawTextures(ui);
        }

        uiEndWindow(ui);

        if (tooltip.size)
        {
            TextStyle style = g_OverlayTextStyle;
            style.font = g_Overlay.font;
            style.scale = ui->scale;
            ovlDrawTooltip(ui, ui->list, &style, ui->input->mouse, tooltip);
        }
    }
    uiEnd(ui);
    mmStackRewind(&g_Overlay.frame, frameStart);
}

void ovlRender(void)
{
    if (!g_Overlay.isShown || !g_Overlay.app.permanent)
    {
        return;
    }

    f64 nowSeconds = sysGetSeconds();
    if (nowSeconds - g_Overlay.lastRenderSeconds > OVL_MAX_FRAME_GAP_SECONDS)
    {
        g_Overlay.sampleStartSeconds = nowSeconds;
        g_Overlay.sampleFrameCount = 0;
    }

    g_Overlay.lastRenderSeconds = nowSeconds;
    g_Overlay.sampleFrameCount += 1;

    f64 elapsedSeconds = nowSeconds - g_Overlay.sampleStartSeconds;
    if (elapsedSeconds >= OVL_FPS_SAMPLE_SECONDS)
    {
        g_Overlay.fps = g_Overlay.sampleFrameCount / elapsedSeconds;
        g_Overlay.sampleStartSeconds = nowSeconds;
        g_Overlay.sampleFrameCount = 0;
    }

    rSubmit(g_Overlay.list);
}

#undef MM_SCOPE_NAME
