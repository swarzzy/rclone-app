#pragma once

#include "Base.h"
#include "Maths.h"
#include "Memory.h"

// NOTE: Render API. App code fills a DrawList, the backend draws it. One backend per build, picked by the build program.

#define DRAW_MAX_VERTICES 65536
#define DRAW_MAX_INDICES (DRAW_MAX_VERTICES * 3)
#define DRAW_MAX_COMMANDS 1024
#define RENDER_MAX_TEXTURES 64
// NOTE: Texture 0 is a built-in white pixel, so untextured shapes use it with any UV.
#define RENDER_WHITE_TEXTURE 0
// NOTE: The renderer keeps every texture's pixels, except a growable atlas's, in blocks of this allocation size (minus a
// link to the next block). A row never crosses blocks: 4 KB blocks would hold no RGBA row wider than 1022 pixels. 64 KB
// ones hold rows up to 16382 RGBA pixels.
#define RENDER_TEXTURE_BLOCK_ALLOCATION_SIZE Kilobytes(64)

// NOTE: Byte order R, G, B, A in memory, which the backend reads as R8G8B8A8_UNORM.
#define DrawColor(r, g, b, a) ((u32)(r) | ((u32)(g) << 8) | ((u32)(b) << 16) | ((u32)(a) << 24))

// NOTE: Positions are in pixels, origin at the top-left corner of the window. The color multiplies the texture.
typedef struct DrawVertex
{
    Vector2 position;
    Vector2 uv;
    u32 color;
} DrawVertex;

typedef struct DrawRect
{
    i32 x0;
    i32 y0;
    i32 x1;
    i32 y1;
} DrawRect;

typedef enum RenderFormat
{
    RenderFormat_Rgba8, // NOTE: R, G, B, A bytes (DrawColor order), alpha not premultiplied.
    RenderFormat_R8, // NOTE: One byte per pixel.
    RenderFormat_Count
} RenderFormat;

static inline uptr rGetFormatPixelSize(RenderFormat format)
{
    return format == RenderFormat_R8 ? 1 : 4;
}

typedef struct RenderTextureInfo
{
    const char* name;
    u32 width;
    u32 height;
    RenderFormat format;
    u32 blockCount;
    uptr allocatedSize; // NOTE: Bytes the texture's blocks take, unused space and links included, or an atlas's pixels.
} RenderTextureInfo;

#define RENDER_DISTANCE_PER_TEXEL 32 // NOTE: In every distance field; psDistanceField has the same number.

// NOTE: The pixel shader a command draws with.
typedef enum DrawShader
{
    DrawShader_Textured, // NOTE: Texture times vertex color.
    // NOTE: A distance field in the texture's R channel, 128 on the outline and more inside, changing by
    // RENDER_DISTANCE_PER_TEXEL: the shape is filled with the vertex color and its edge antialiased at any scale.
    DrawShader_DistanceField,
    DrawShader_Count
} DrawShader;

// NOTE: A run of indices drawn with one clip rect, one texture and one shader. The clip is a scissor rect in window pixels: a
// scrollview sets it to its own rect, so rows scrolled partly out of view are cut at the view's edge.
typedef struct DrawCommand
{
    DrawRect clip;
    u32 texture;
    DrawShader shader;
    u32 indexOffset;
    u32 indexCount;
} DrawCommand;

// NOTE: A part of a texture and how to draw it.
typedef struct Sprite
{
    u32 texture;
    DrawRect rect; // NOTE: The visible shape's box, in texels.
    i32 padding; // NOTE: Texels of distance field around rect. They are drawn too: the edge's soft pixels can reach there.
    f32 cornerSize; // NOTE: Pixels on screen. Above 0: nine slices, cut at the sprite's middle. 0: one stretched quad.
    DrawShader shader;
} Sprite;

typedef struct DrawList
{
    u32 vertexCount;
    u32 indexCount;
    u32 commandCount;
    DrawVertex vertices[DRAW_MAX_VERTICES];
    u32 indices[DRAW_MAX_INDICES];
    DrawCommand commands[DRAW_MAX_COMMANDS];
} DrawList;

// NOTE: window is the platform's window handle (an HWND on Windows). textureBlocks holds the CPU copy of every texture
// but the atlases; its blocks are RENDER_TEXTURE_BLOCK_ALLOCATION_SIZE. Returns 0 when no device could be created.
b32 rInit(void* window, BlockAllocator* textureBlocks);
// NOTE: Blocks until the display can take a new frame (at most one frame is in flight). Call it once before reading
// input for a frame that will be drawn, then always draw it: each wait must pair with one rEndFrame.
void rWaitForFrame(void);
// NOTE: Resizes the back buffer when the size changed, then clears it. Rebuilds the device first if it was lost;
// returns 0 only when that fails, and then nothing can be drawn.
b32 rBeginFrame(u32 width, u32 height, u32 clearColor);
void rSubmit(const DrawList* list);
// NOTE: For the debug overlay: 0 draws distance fields with the shader from before the UV edge width and gamma correction. On at
// start; takes effect from the next rSubmit.
void rSetImprovedDistanceFields(b32 isEnabled);
// NOTE: Copies the back buffer, as drawn so far this frame, into pixels: RGBA8 in DrawColor byte order, alpha 255. Call
// between rSubmit and rEndFrame. Returns 0 when width and height aren't the back buffer's or the copy failed.
b32 rReadPixels(u32* pixels, u32 width, u32 height);
// NOTE: Returns 0 when the device was lost during the frame; the next rBeginFrame rebuilds it.
b32 rEndFrame(void);
// NOTE: Test hook (UI script lose-device): from now on Present fails with DEVICE_REMOVED, as when the GPU drops, so the
// renderer finds the loss itself in rEndFrame and the next rBeginFrame builds a new device.
void rLoseDevice(void);
// NOTE: Copies pixels, width * height pixels of the format, into the renderer's own blocks, which it uploads again after
// a device loss; pixels 0 gives zeros. name is a static string, kept with the texture. Returns 0 (the white texture)
// when all RENDER_MAX_TEXTURES slots are taken, a side is longer than the GPU takes, a row doesn't fit in a block, the
// blocks run out or the GPU is out of memory.
u32 rCreateTexture(const char* name, const void* pixels, u32 width, u32 height, RenderFormat format);
// NOTE: Frees the texture's blocks and GPU texture; a later rCreateTexture may reuse its slot, so use the id it returns.
// Destroying the white texture is a programmer error.
void rDestroyTexture(u32 texture);
// NOTE: An R8 texture of zeros that starts at height rows and can grow to maxHeight. The renderer's copy reserves address
// space for maxHeight and commits only the rows in use. Returns 0 (the white texture) when all slots are taken, a side
// is longer than the GPU takes, or the OS or the GPU is out of memory.
u32 rCreateGrowableAtlas(const char* name, u32 width, u32 height, u32 maxHeight);
// NOTE: Adds rows of zeros below, keeping the id and the pixels. UVs change, so a DrawList from before it is stale.
// Returns 0 past maxHeight or when the OS or the GPU is out of memory; the atlas then keeps its old height.
b32 rGrowAtlas(u32 texture, u32 height);
// NOTE: Copies pixels, the rect's rows one after another, into the atlas and uploads them.
void rUpdateAtlas(u32 texture, DrawRect rect, const u8* pixels);
// NOTE: Textures are slots [0, RENDER_MAX_TEXTURES); 0 for a destroyed or unused slot.
const RenderTextureInfo* rGetTexture(u32 texture);

static inline void rListReset(DrawList* list, DrawRect clip)
{
    list->vertexCount = 0;
    list->indexCount = 0;
    list->commandCount = 1;
    DrawCommand first =
    {
        .clip = clip,
        .texture = RENDER_WHITE_TEXTURE,
        .shader = DrawShader_Textured,
    };
    list->commands[0] = first;
}

// NOTE: Starts a new command only when the state changes and the last one has indices.
static inline void rListSetState(DrawList* list, DrawRect clip, u32 texture, DrawShader shader)
{
    DrawCommand* last = &list->commands[list->commandCount - 1];
    if (last->indexCount == 0)
    {
        last->clip = clip;
        last->texture = texture;
        last->shader = shader;
        return;
    }

    b32 isSameClip = last->clip.x0 == clip.x0 && last->clip.y0 == clip.y0 && last->clip.x1 == clip.x1 && last->clip.y1 == clip.y1;
    if (isSameClip && last->texture == texture && last->shader == shader)
    {
        return;
    }

    if (list->commandCount == DRAW_MAX_COMMANDS)
    {
        InvalidPath;
        return;
    }

    DrawCommand next =
    {
        .clip = clip,
        .texture = texture,
        .shader = shader,
        .indexOffset = list->indexCount,
    };
    list->commands[list->commandCount] = next;
    list->commandCount += 1;
}

// NOTE: indices are relative to the vertices pushed in the same call.
static inline void rListPush(DrawList* list, const DrawVertex* vertices, u32 vertexCount, const u32* indices, u32 indexCount)
{
    if (vertexCount > DRAW_MAX_VERTICES - list->vertexCount || indexCount > DRAW_MAX_INDICES - list->indexCount)
    {
        InvalidPath;
        return;
    }

    for (u32 i = 0; i < vertexCount; i += 1)
    {
        list->vertices[list->vertexCount + i] = vertices[i];
    }
    for (u32 i = 0; i < indexCount; i += 1)
    {
        Assert(indices[i] < vertexCount);
        list->indices[list->indexCount + i] = list->vertexCount + indices[i];
    }
    list->vertexCount += vertexCount;
    list->indexCount += indexCount;
    list->commands[list->commandCount - 1].indexCount += indexCount;
}

// NOTE: Draws the sprite's box at x, y, w, h; its padding goes around that.
static inline void rListPushSprite(DrawList* list, DrawRect clip, const Sprite* sprite, f32 x, f32 y, f32 w, f32 h, u32 color)
{
    const RenderTextureInfo* info = rGetTexture(sprite->texture);
    Assert(info);
    DrawRect rect = sprite->rect;
    f32 rectWidth = (f32)(rect.x1 - rect.x0);
    f32 rectHeight = (f32)(rect.y1 - rect.y0);
    f32 padding = (f32)sprite->padding;
    b32 isSliced = sprite->cornerSize > 0.0f;
    f32 corner = sprite->cornerSize;
    f32 paddingX = padding * (isSliced ? 2.0f * corner : w) / rectWidth;
    f32 paddingY = padding * (isSliced ? 2.0f * corner : h) / rectHeight;

    // NOTE: A grid of vertices, 2 on each side, or 4 when sliced. The two in the middle are at the corners' inner ends and both
    // take the sprite's middle, so what is between them stretches one line of texels.
    u32 last = isSliced ? 3 : 1;
    f32 middleU = 0.5f * (f32)(rect.x0 + rect.x1);
    f32 middleV = 0.5f * (f32)(rect.y0 + rect.y1);
    f32 xs[4] = {x - paddingX, x + corner, x + w - corner};
    f32 ys[4] = {y - paddingY, y + corner, y + h - corner};
    f32 us[4] = {(f32)rect.x0 - padding, middleU, middleU};
    f32 vs[4] = {(f32)rect.y0 - padding, middleV, middleV};
    xs[last] = x + w + paddingX;
    ys[last] = y + h + paddingY;
    us[last] = (f32)rect.x1 + padding;
    vs[last] = (f32)rect.y1 + padding;

    DrawVertex vertices[16];
    u32 vertexCount = 0;
    u32 indices[54];
    u32 indexCount = 0;
    for (u32 row = 0; row <= last; row += 1)
    {
        for (u32 column = 0; column <= last; column += 1)
        {
            DrawVertex vertex =
            {
                .position = MakeVector2(xs[column], ys[row]),
                .uv = MakeVector2(us[column] / (f32)info->width, vs[row] / (f32)info->height),
                .color = color,
            };
            vertices[vertexCount] = vertex;
            if (row < last && column < last)
            {
                u32 below = vertexCount + last + 1;
                u32 quad[6] = {vertexCount, vertexCount + 1, below + 1, vertexCount, below + 1, below};
                for (u32 i = 0; i < ArrayCount(quad); i += 1)
                {
                    indices[indexCount + i] = quad[i];
                }
                indexCount += ArrayCount(quad);
            }
            vertexCount += 1;
        }
    }

    rListSetState(list, clip, sprite->texture, sprite->shader);
    rListPush(list, vertices, vertexCount, indices, indexCount);
}
