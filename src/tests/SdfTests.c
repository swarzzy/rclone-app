// Distance fields from images (Sdf.c).

#define TEST_SDF_IMAGE_SIDE 160 // NOTE: 10 texels, 26 with the padding.

static u32 g_TestSdfPixels[TEST_SDF_IMAGE_SIDE * TEST_SDF_IMAGE_SIDE];
static _Alignas(16) u8 g_TestSdfScratchMemory[Megabytes(2)];

static b32 testCreateSdf(MemoryStack* stack, u32 width, u32 height, Image* field)
{
    MemoryStack scratch = mmStackCreate(g_TestSdfScratchMemory, sizeof(g_TestSdfScratchMemory));
    Image image =
    {
        .pixels = g_TestSdfPixels,
        .width = width,
        .height = height,
    };
    b32 ok = sdfCreateFromImage(stack, &scratch, &image, field);
    ExpectEq(scratch.used, 0);
    return ok;
}

#define TEST_SDF_STRAIGHT 0.5 // NOTE: Levels: exact but for rounding.
#define TEST_SDF_CURVED 2.5 // NOTE: Levels: a texel averages over its area, which differs from its center where the field curves or peaks.

// NOTE: distance is in texels, positive inside.
static void testExpectSdfTexel(Image field, u32 x, u32 y, f64 distance, f64 tolerance)
{
    f64 expected = fmax(0.0, fmin(128.0 + distance * RENDER_DISTANCE_PER_TEXEL, 255.0));
    u32 texel = field.pixels[y * field.width + x];
    u32 value = texel & 0xFF;
    Expect(fabs(value - expected) <= tolerance);
    Expect(texel == DrawColor(value, value, value, 255));
}

Test(SdfSquare)
{
    // NOTE: Texels 2 to 8 of the image, 10 to 16 of the field. The color must not matter.
    memset(g_TestSdfPixels, 0, sizeof(g_TestSdfPixels));
    for (u32 y = 32; y < 128; y += 1)
    {
        for (u32 x = 32; x < 128; x += 1)
        {
            g_TestSdfPixels[y * TEST_SDF_IMAGE_SIDE + x] = DrawColor(x, y, 0, 255);
        }
    }
    MemoryStack stack = mmStackCreate(g_TestSpriteMemory, sizeof(g_TestSpriteMemory));
    Image field = {0};
    Require(testCreateSdf(&stack, TEST_SDF_IMAGE_SIDE, TEST_SDF_IMAGE_SIDE, &field));
    ExpectEq(field.width, 26);
    ExpectEq(field.height, 26);

    // NOTE: Texel centers across the left, right, top and bottom edges, short of the middle, where two edges are as near.
    for (u32 i = 0; i < 5; i += 1)
    {
        f64 distance = (f64)i - 2.5;
        testExpectSdfTexel(field, 7 + i, 13, distance, TEST_SDF_STRAIGHT);
        testExpectSdfTexel(field, 18 - i, 13, distance, TEST_SDF_STRAIGHT);
        testExpectSdfTexel(field, 13, 7 + i, distance, TEST_SDF_STRAIGHT);
        testExpectSdfTexel(field, 13, 18 - i, distance, TEST_SDF_STRAIGHT);
    }
    // NOTE: Outside a corner the distance is to the corner itself.
    testExpectSdfTexel(field, 8, 8, -hypot(1.5, 1.5), TEST_SDF_CURVED);
    testExpectSdfTexel(field, 0, 0, -10.0, TEST_SDF_STRAIGHT);
}

Test(SdfCircle)
{
    memset(g_TestSdfPixels, 0, sizeof(g_TestSdfPixels));
    for (u32 i = 0; i < ArrayCount(g_TestSdfPixels); i += 1)
    {
        f64 x = (f64)(i % TEST_SDF_IMAGE_SIDE) + 0.5 - 80.0;
        f64 y = (f64)(i / TEST_SDF_IMAGE_SIDE) + 0.5 - 80.0;
        // NOTE: The outside is nearly half transparent, just under the limit.
        g_TestSdfPixels[i] = DrawColor(255, 255, 255, x * x + y * y < 64.0 * 64.0 ? 128 : 127);
    }
    MemoryStack stack = mmStackCreate(g_TestSpriteMemory, sizeof(g_TestSpriteMemory));
    Image field = {0};
    Require(testCreateSdf(&stack, TEST_SDF_IMAGE_SIDE, TEST_SDF_IMAGE_SIDE, &field));
    for (u32 i = 0; i < field.width * field.height; i += 1)
    {
        u32 x = i % field.width;
        u32 y = i / field.width;
        f64 centerDistance = hypot((f64)x + 0.5 - 13.0, (f64)y + 0.5 - 13.0);
        testExpectSdfTexel(field, x, y, 4.0 - centerDistance, TEST_SDF_CURVED);
    }
}

Test(SdfBadImage)
{
    MemoryStack stack = mmStackCreate(g_TestSpriteMemory, sizeof(g_TestSpriteMemory));
    Image field = {0};
    memset(g_TestSdfPixels, 0, sizeof(g_TestSdfPixels));
    Expect(!testCreateSdf(&stack, 32, 16, &field)); // NOTE: Empty.
    memset(g_TestSdfPixels, 0xFF, sizeof(g_TestSdfPixels));
    Expect(!testCreateSdf(&stack, 24, 16, &field));
    Expect(!testCreateSdf(&stack, 16, 24, &field));
    ExpectEq(stack.used, 0);
    Expect(!field.pixels);

    // NOTE: Not square: a full image is a 2x1 texel box.
    Require(testCreateSdf(&stack, 32, 16, &field));
    ExpectEq(field.width, 18);
    ExpectEq(field.height, 17);
    testExpectSdfTexel(field, 7, 8, -0.5, TEST_SDF_STRAIGHT);
    testExpectSdfTexel(field, 8, 7, -0.5, TEST_SDF_STRAIGHT);
}
