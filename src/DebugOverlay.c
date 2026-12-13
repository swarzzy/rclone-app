#include "DebugOverlay.h"
#include "App.h"
#include "ProggyFont.h"
#include "UiInternal.h"
#include "Utf8.h"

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

// NOTE: The panel behind the stats, 96-DPI units: wide enough for the longest line, high enough for five lines of
// OVL_TEXT_SIZE text and the UI's padding around them.
#define OVL_PANEL_WIDTH 368.0f
#define OVL_PANEL_HEIGHT 116.0f
// NOTE: ProggyForever's 440-unit advance at 1000 units/em lands near 7 pixels at 96 DPI.
#define OVL_TEXT_SIZE 16.0f
#define OVL_MIN_MAP_BODY 32.0f
#define OVL_MAP_PADDING 8.0f
#define OVL_LABEL_HEIGHT 20.0f
#define OVL_LABEL_INSET 3.0f
#define OVL_MIN_TILE_PIXELS 3
#define OVL_TILE_GAP 1
#define OVL_HOVER_BORDER 2.0f
#define OVL_TOOLTIP_PADDING 5.0f
#define OVL_TOOLTIP_OFFSET 14.0f

typedef struct OvlTile
{
    const char* name;
    uptr bytes;
    DrawRect rect;
    u32 color;
    const struct OvlTile* parent;
} OvlTile;

typedef struct OverlayState
{
    MemoryStack permanent;
    MemoryStack frame;
    UiContext* ui;
    TextFont* font;
    DrawList* list;
    SysInput layoutInput;
    b32 shown;
    f64 sampleStart;
    u32 frames;
    f64 fps;
    f64 lastRender;
} OverlayState;

static OverlayState g_Overlay;

static i32 ovlMapHeight(i32 available, i32 pad, i32 minimum, i32* mapCount)
{
    i32 split = (available - 3 * pad) / 2;
    if (split >= minimum)
    {
        *mapCount = 2;
        return split;
    }
    i32 single = available - 2 * pad;
    if (single >= minimum)
    {
        *mapCount = 1;
        return single;
    }
    *mapCount = 0;
    return 0;
}

b32 ovlInit(void)
{
    g_Overlay.permanent = mmStackReserve(Megabytes(32));
    g_Overlay.frame = mmStackReserve(Megabytes(1));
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
    g_Overlay.font = text ? txtAddFont(text, fontBytes) : 0;
    if (!g_Overlay.font)
    {
        return 0;
    }

    txtPrewarm(text, g_Overlay.font, ' ', '~');
    g_Overlay.ui = uiCreate(&g_Overlay.permanent, text, g_Overlay.font);
    return g_Overlay.ui != 0;
}

b32 ovlUpdate(SysInput* input, f32 dt)
{
    (void)dt;
    if (!g_Overlay.ui)
    {
        return 0;
    }

    if (sysGetKeyPressed(input, Key_F1))
    {
        g_Overlay.shown = !g_Overlay.shown;
        g_Overlay.sampleStart = sysGetSeconds();
        g_Overlay.frames = 0;
        g_Overlay.fps = 0.0;
    }

    g_Overlay.layoutInput.windowWidth = input->windowWidth;
    g_Overlay.layoutInput.windowHeight = input->windowHeight;
    g_Overlay.layoutInput.dpiScale = input->dpiScale;
    g_Overlay.layoutInput.mouse = input->mouse;
    g_Overlay.layoutInput.mouseInWindow = input->mouseInWindow;
    return g_Overlay.shown;
}

static void ovlFormatSize(char* buffer, i32 capacity, uptr size)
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

// NOTE: The overlay's lines for the app's stats, on stack.
static Str32 ovlStatsText(MemoryStack* stack, AppStats stats, f64 fps)
{
    f64 frameMs = fps > 0.0 ? 1000.0 / fps : 0.0;
    u32 widgets = stats.ui && stats.ui->last ? stats.ui->last->count : 0;
    char permanentUsed[32];
    char permanentCommitted[32];
    char frameUsed[32];
    ovlFormatSize(permanentUsed, sizeof(permanentUsed), stats.permanent->used);
    ovlFormatSize(permanentCommitted, sizeof(permanentCommitted), stats.permanent->committed);
    ovlFormatSize(frameUsed, sizeof(frameUsed), stats.frame->used);
    char text[256];
    i32 length = stbsp_snprintf(text, sizeof(text),
        "fps %.0f   frame %.1f ms\npermanent %s / %s\nframe %s\nwidgets %u\n"
        "vertices %u   triangles %u   draw calls %u",
        fps, frameMs, permanentUsed, permanentCommitted, frameUsed, widgets,
        stats.list->vertexCount, stats.list->indexCount / 3, stats.list->commandCount);
    Str8 utf8 =
    {
        .data = (u8*)text,
        .size = (uptr)length,
    };
    return utf8ToStr32(stack, utf8);
}

typedef struct OvlScopeLinks
{
    u32 firstChild;
    u32 nextSibling;
} OvlScopeLinks;

static void ovlLayoutChildren(const MemoryStack* stack, const OvlScopeLinks* links, u32 parent, uptr bytes, DrawRect rect,
    i32 labelHeight, const OvlTile* parentTile, OvlTile* tiles, u32* count)
{
    i32 width = rect.x1 - rect.x0;
    i32 height = rect.y1 - rect.y0;
    if (!bytes || width < OVL_MIN_TILE_PIXELS || height < OVL_MIN_TILE_PIXELS)
    {
        return;
    }

    static const u32 colors[] =
    {
        DrawColor(68, 123, 170, 255), DrawColor(80, 146, 104, 255), DrawColor(157, 101, 150, 255),
        DrawColor(169, 115, 64, 255), DrawColor(66, 142, 147, 255),
    };
    u32 childColor = parentTile ? 0xff000000u | ((parentTile->color & 0x00fefefeu) >> 1) : 0;
    b32 horizontal = width >= height;
    i32 span = horizontal ? width : height;
    uptr assigned = 0;
    u32 sibling = 0;
    for (u32 id = links[parent].firstChild; id <= stack->scopeCount;
        id = id ? links[id].nextSibling : stack->scopeCount + 1)
    {
        // NOTE: The last slice accounts for bytes outside the immediate children.
        b32 remainder = id == 0;
        const MemoryScope* scope = remainder ? 0 : &stack->scopes[id - 1];
        uptr size = scope ? scope->end - scope->start : bytes - assigned;
        if (!size)
        {
            continue;
        }
        i32 start = (i32)((f64)span * (f64)assigned / (f64)bytes + 0.5);
        assigned += size;
        i32 end = (i32)((f64)span * (f64)assigned / (f64)bytes + 0.5);
        u32 color = childColor;
        if (!parent)
        {
            color = remainder ? DrawColor(78, 82, 91, 255) : colors[sibling % ArrayCount(colors)];
        }
        sibling += 1;
        if (end - start < OVL_MIN_TILE_PIXELS)
        {
            continue;
        }
        DrawRect tileRect = rect;
        if (horizontal)
        {
            tileRect.x0 = rect.x0 + start;
            tileRect.x1 = rect.x0 + end;
        }
        else
        {
            tileRect.y0 = rect.y0 + start;
            tileRect.y1 = rect.y0 + end;
        }
        OvlTile tile =
        {
            .name = scope ? scope->name : (parent ? "other" : "untracked"),
            .bytes = size,
            .rect = tileRect,
            .color = color,
            .parent = parentTile,
        };
        OvlTile* placed = &tiles[*count];
        *placed = tile;
        *count += 1;

        if (id && links[id].firstChild)
        {
            tileRect.y0 += labelHeight;
            ovlLayoutChildren(stack, links, id, size, tileRect, labelHeight, placed, tiles, count);
        }
    }
}

// NOTE: The caller provides room for the records, at most one remainder per record, and the root remainder.
static u32 ovlLayout(const MemoryStack* stack, DrawRect rect, i32 labelHeight, OvlTile* tiles)
{
    Assert(stack->scopeCount <= APP_MEMORY_SCOPE_CAPACITY);
    OvlScopeLinks links[APP_MEMORY_SCOPE_CAPACITY + 1] = {0};
    for (u32 id = stack->scopeCount; id > 0; id -= 1)
    {
        const MemoryScope* scope = &stack->scopes[id - 1];
        u32 parent = 0;
        // NOTE: The first later container is the innermost parent, even for equal ranges.
        for (u32 next = id + 1; next <= stack->scopeCount; next += 1)
        {
            const MemoryScope* outer = &stack->scopes[next - 1];
            if (outer->start <= scope->start && outer->end >= scope->end)
            {
                parent = next;
                break;
            }
        }
        links[id].nextSibling = links[parent].firstChild;
        links[parent].firstChild = id;
    }

    u32 count = 0;
    ovlLayoutChildren(stack, links, 0, stack->used, rect, labelHeight, 0, tiles, &count);
    return count;
}

static DrawRect ovlTileFillRect(const OvlTile* tile)
{
    DrawRect rect = tile->rect;
    rect.x1 -= OVL_TILE_GAP;
    rect.y1 -= OVL_TILE_GAP;
    return rect;
}

static const OvlTile* ovlHitTile(const OvlTile* tiles, u32 count, Vector2 mouse)
{
    // NOTE: Layout emits parents before their descendants, which never overlap their parent's label row.
    while (count)
    {
        const OvlTile* tile = &tiles[--count];
        DrawRect rect = ovlTileFillRect(tile);
        if (mouse.x >= (f32)rect.x0 && mouse.x < (f32)rect.x1 &&
            mouse.y >= (f32)rect.y0 && mouse.y < (f32)rect.y1)
        {
            return tile;
        }
    }
    return 0;
}

static void ovlFill(DrawList* list, DrawRect rect, DrawRect clip, u32 color)
{
    DrawVertex vertices[] =
    {
        {
            .position =
            {
                .x = (f32)rect.x0,
                .y = (f32)rect.y0,
            },
            .color = color,
        },
        {
            .position =
            {
                .x = (f32)rect.x1,
                .y = (f32)rect.y0,
            },
            .color = color,
        },
        {
            .position =
            {
                .x = (f32)rect.x1,
                .y = (f32)rect.y1,
            },
            .color = color,
        },
        {
            .position =
            {
                .x = (f32)rect.x0,
                .y = (f32)rect.y1,
            },
            .color = color,
        },
    };
    const u32 indices[] = {0, 1, 2, 0, 2, 3};
    rListSetState(list, clip, RENDER_WHITE_TEXTURE, DrawShader_Textured);
    rListPush(list, vertices, ArrayCount(vertices), indices, ArrayCount(indices));
}

static void ovlDrawLabel(UiContext* ui, DrawList* list, const TextStyle* style, DrawRect rect, Str32 label)
{
    DrawRect clip =
    {
        .x0 = iMax(rect.x0, ui->clips[0].x0),
        .y0 = iMax(rect.y0, ui->clips[0].y0),
        .x1 = iMin(rect.x1, ui->clips[0].x1),
        .y1 = iMin(rect.y1, ui->clips[0].y1),
    };
    if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1)
    {
        return;
    }
    TextBox box =
    {
        .x = (f32)rect.x0 + OVL_LABEL_INSET * ui->scale,
        .y = (f32)rect.y0,
        .w = (f32)(rect.x1 - rect.x0),
        .h = (f32)(rect.y1 - rect.y0),
    };
    txtDraw(ui->text, list, clip, label, style, box);
}

static Str32 ovlTileLabel(MemoryStack* stack, const OvlTile* tile, b32 includeParents)
{
    char size[32];
    ovlFormatSize(size, sizeof(size), tile->bytes);
    const Str32 separator = Str32Lit(" / ");
    uptr sizeLength = strlen(size);
    uptr nameEnd = strlen(tile->name);
    for (const OvlTile* parent = includeParents ? tile->parent : 0; parent; parent = parent->parent)
    {
        nameEnd += strlen(parent->name) + separator.size;
    }
    uptr length = nameEnd + sizeLength + (includeParents ? 2 : 3);
    u32* data = mmStackPushAligned(stack, length * sizeof(*data), _Alignof(u32));
    Str32 label = {0};
    if (!data)
    {
        return label;
    }

    // NOTE: Scope names and formatted sizes are ASCII.
    uptr sizeStart = 0;
    if (includeParents)
    {
        data[sizeLength] = ' ';
        data[sizeLength + 1] = ' ';
        nameEnd = length;
    }
    else
    {
        data[nameEnd] = ' ';
        data[nameEnd + 1] = '(';
        data[length - 1] = ')';
        sizeStart = nameEnd + 2;
    }
    for (uptr i = 0; i < sizeLength; i += 1)
    {
        data[sizeStart + i] = (u8)size[i];
    }
    for (const OvlTile* part = tile; part; part = includeParents ? part->parent : 0)
    {
        uptr nameLength = strlen(part->name);
        nameEnd -= nameLength;
        for (uptr i = 0; i < nameLength; i += 1)
        {
            data[nameEnd + i] = (u8)part->name[i];
        }
        if (includeParents && part->parent)
        {
            nameEnd -= separator.size;
            memcpy(data + nameEnd, separator.data, separator.size * sizeof(*data));
        }
    }
    label.data = data;
    label.size = length;
    return label;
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
    i32 pad = (i32)fCeil(OVL_TOOLTIP_PADDING * ui->scale);
    i32 offset = (i32)fCeil(OVL_TOOLTIP_OFFSET * ui->scale);
    i32 width = iMin((i32)fCeil(size.x) + 2 * pad, clip.x1 - clip.x0);
    i32 height = iMin((i32)fCeil(size.y) + 2 * pad, clip.y1 - clip.y0);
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
    box.x = (f32)(x + pad);
    box.y = (f32)(y + pad);
    box.w = size.x;
    box.h = size.y;
    txtDraw(ui->text, list, rect, label, style, box);
}

static void ovlDrawMap(UiContext* ui, DrawList* list, const TextStyle* style, const MemoryStack* stack,
    const char* name, DrawRect rect, i32 labelHeight, Str32* tooltip)
{
    char used[32];
    char committed[32];
    char text[128];
    ovlFormatSize(used, sizeof(used), stack->used);
    ovlFormatSize(committed, sizeof(committed), stack->committed);
    i32 length = stbsp_snprintf(text, sizeof(text), "%s %s / committed %s", name, used, committed);
    DrawRect title = rect;
    title.y1 = title.y0 + labelHeight;
    Str8 label =
    {
        .data = (u8*)text,
        .size = (uptr)length,
    };
    ovlDrawLabel(ui, list, style, title, utf8ToStr32(&g_Overlay.frame, label));

    rect.y0 = title.y1;
    OvlTile tiles[2 * APP_MEMORY_SCOPE_CAPACITY + 1];
    u32 count = ovlLayout(stack, rect, labelHeight, tiles);
    for (u32 i = 0; i < count; i += 1)
    {
        OvlTile* tile = &tiles[i];
        DrawRect fill = ovlTileFillRect(tile);
        ovlFill(list, fill, ui->clips[0], tile->color);
        DrawRect row = fill;
        row.y1 = iMin(row.y1, row.y0 + labelHeight);
        MemoryStackMark labelStart = mmStackGetMark(&g_Overlay.frame);
        Str32 tileLabel = ovlTileLabel(&g_Overlay.frame, tile, 0);
        ovlDrawLabel(ui, list, style, row, tileLabel);
        mmStackRewind(&g_Overlay.frame, labelStart);
    }
    const SysInput* input = &g_Overlay.layoutInput;
    const OvlTile* hovered = input->mouseInWindow ? ovlHitTile(tiles, count, input->mouse) : 0;
    if (hovered)
    {
        ovlDrawOutline(list, ovlTileFillRect(hovered), ui->clips[0], ui->scale);
        *tooltip = ovlTileLabel(&g_Overlay.frame, hovered, 1);
    }
}

void ovlRender(void)
{
    if (!g_Overlay.shown)
    {
        return;
    }

    // NOTE: A gap with no frames (minimized, idle) starts a new sample, so it doesn't read as a slow frame.
    f64 now = sysGetSeconds();
    if (now - g_Overlay.lastRender > 0.25)
    {
        g_Overlay.sampleStart = now;
        g_Overlay.frames = 0;
    }
    g_Overlay.lastRender = now;
    g_Overlay.frames += 1;
    f64 elapsed = now - g_Overlay.sampleStart;
    if (elapsed >= 0.5)
    {
        g_Overlay.fps = g_Overlay.frames / elapsed;
        g_Overlay.sampleStart = now;
        g_Overlay.frames = 0;
    }

    MemoryStackMark frameStart = mmStackGetMark(&g_Overlay.frame);
    UiContext* ui = g_Overlay.ui;
    DrawList* list = g_Overlay.list;
    uiBegin(ui, &g_Overlay.layoutInput, list);
    i32 width = g_Overlay.layoutInput.windowWidth;
    i32 panelHeight = (i32)(OVL_PANEL_HEIGHT * ui->scale);
    i32 pad = (i32)(OVL_MAP_PADDING * ui->scale);
    i32 labelHeight = (i32)(OVL_LABEL_HEIGHT * ui->scale);
    i32 minimum = labelHeight + (i32)(OVL_MIN_MAP_BODY * ui->scale);
    i32 mapCount;
    i32 mapHeight = ovlMapHeight(g_Overlay.layoutInput.windowHeight - panelHeight, pad,
        minimum, &mapCount);
    u32 color = DrawColor(12, 14, 18, 224);
    DrawRect panel =
    {
        .x1 = (i32)(OVL_PANEL_WIDTH * ui->scale),
        .y1 = panelHeight,
    };
    DrawRect maps =
    {
        .y0 = panelHeight,
        .x1 = width,
        .y1 = panelHeight + mapCount * mapHeight + (mapCount + 1) * pad,
    };
    ovlFill(list, panel, ui->clips[0], color);

    TextStyle style =
    {
        .font = g_Overlay.font,
        .size = OVL_TEXT_SIZE,
        .color = DrawColor(240, 242, 245, 255),
    };
    // NOTE: The app has already updated, including on frames with multiple update ticks.
    AppStats stats = appGetStats();
    uiText(ui, ovlStatsText(&g_Overlay.frame, stats, g_Overlay.fps), &style, 0.0f, 0.0f);
    style.scale = ui->scale;
    Str32 tooltip = {0};
    if (mapCount && width - 2 * pad >= OVL_MIN_TILE_PIXELS)
    {
        ovlFill(list, maps, ui->clips[0], color);
        DrawRect map =
        {
            .x0 = pad,
            .y0 = maps.y0 + pad,
            .x1 = width - pad,
            .y1 = maps.y0 + pad + mapHeight,
        };
        ovlDrawMap(ui, list, &style, stats.permanent, "permanent", map, labelHeight, &tooltip);
        if (mapCount == 2)
        {
            map.y0 = map.y1 + pad;
            map.y1 = map.y0 + mapHeight;
            ovlDrawMap(ui, list, &style, stats.frame, "frame", map, labelHeight, &tooltip);
        }
    }
    if (tooltip.size)
    {
        ovlDrawTooltip(ui, list, &style, g_Overlay.layoutInput.mouse, tooltip);
    }
    uiEnd(ui);
    mmStackRewind(&g_Overlay.frame, frameStart);
    rSubmit(list);
}
