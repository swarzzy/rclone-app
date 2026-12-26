// Distance fields from images (Sdf.c).

#define TEST_SDF_IMAGE_SIDE 160 // NOTE: 10 texels, 26 with the padding.
#define TEST_SDF_FIELD_SIDE 26
#define TEST_SDF_STRAIGHT 0.5 // NOTE: Levels: exact but for rounding.
#define TEST_SDF_CURVED 2.5 // NOTE: Levels: a texel averages over its area, which differs from its center where the field curves or peaks.

static u8 g_TestSdfPixels[TEST_SDF_IMAGE_SIDE * TEST_SDF_IMAGE_SIDE * 4];

// NOTE: distance is in texels, positive inside.
static void testExpectSdfTexel(const u8* field, i32 fieldWidth, i32 x, i32 y, f64 distance, f64 tolerance)
{
    f64 expected = fmax(0.0, fmin(128.0 + distance * RENDER_DISTANCE_PER_TEXEL, 255.0));
    Expect(fabs(field[y * fieldWidth + x] - expected) <= tolerance);
}

Test(SdfSquare)
{
    // NOTE: Texels 2 to 8 of the image, 10 to 16 of the field. The color must not matter.
    for (i32 i = 0; i < TEST_SDF_IMAGE_SIDE * TEST_SDF_IMAGE_SIDE; i += 1)
    {
        i32 x = i % TEST_SDF_IMAGE_SIDE;
        i32 y = i / TEST_SDF_IMAGE_SIDE;
        b32 isInside = x >= 32 && x < 128 && y >= 32 && y < 128;
        g_TestSdfPixels[i * 4] = (u8)x;
        g_TestSdfPixels[i * 4 + 3] = isInside ? 255 : 0;
    }
    i32 width = 0;
    i32 height = 0;
    u8* field = sdfCreateField(g_TestSdfPixels, TEST_SDF_IMAGE_SIDE, TEST_SDF_IMAGE_SIDE, &width, &height);
    ExpectEq(width, TEST_SDF_FIELD_SIDE);
    ExpectEq(height, TEST_SDF_FIELD_SIDE);

    // NOTE: Texel centers across the left, right, top and bottom edges, short of the middle, where two edges are as near.
    for (i32 i = 0; i < 5; i += 1)
    {
        f64 distance = i - 2.5;
        testExpectSdfTexel(field, width, 7 + i, 13, distance, TEST_SDF_STRAIGHT);
        testExpectSdfTexel(field, width, 18 - i, 13, distance, TEST_SDF_STRAIGHT);
        testExpectSdfTexel(field, width, 13, 7 + i, distance, TEST_SDF_STRAIGHT);
        testExpectSdfTexel(field, width, 13, 18 - i, distance, TEST_SDF_STRAIGHT);
    }
    // NOTE: Outside a corner the distance is to the corner itself.
    testExpectSdfTexel(field, width, 8, 8, -hypot(1.5, 1.5), TEST_SDF_CURVED);
    testExpectSdfTexel(field, width, 0, 0, -10.0, TEST_SDF_STRAIGHT);
    free(field);
}

Test(SdfCircle)
{
    for (i32 i = 0; i < TEST_SDF_IMAGE_SIDE * TEST_SDF_IMAGE_SIDE; i += 1)
    {
        f64 x = i % TEST_SDF_IMAGE_SIDE + 0.5 - 80.0;
        f64 y = i / TEST_SDF_IMAGE_SIDE + 0.5 - 80.0;
        // NOTE: The outside is nearly half transparent, just under the limit.
        g_TestSdfPixels[i * 4 + 3] = x * x + y * y < 64.0 * 64.0 ? 128 : 127;
    }
    i32 width = 0;
    i32 height = 0;
    u8* field = sdfCreateField(g_TestSdfPixels, TEST_SDF_IMAGE_SIDE, TEST_SDF_IMAGE_SIDE, &width, &height);
    Require(width == TEST_SDF_FIELD_SIDE && height == TEST_SDF_FIELD_SIDE);
    for (i32 i = 0; i < width * height; i += 1)
    {
        i32 x = i % width;
        i32 y = i / width;
        f64 centerDistance = hypot(x + 0.5 - 13.0, y + 0.5 - 13.0);
        testExpectSdfTexel(field, width, x, y, 4.0 - centerDistance, TEST_SDF_CURVED);
    }
    free(field);
}

Test(SdfNotSquare)
{
    // NOTE: A full image is a 2x1 texel box.
    memset(g_TestSdfPixels, 0xFF, sizeof(g_TestSdfPixels));
    i32 width = 0;
    i32 height = 0;
    u8* field = sdfCreateField(g_TestSdfPixels, 32, 16, &width, &height);
    ExpectEq(width, 18);
    ExpectEq(height, 17);
    testExpectSdfTexel(field, width, 7, 8, -0.5, TEST_SDF_STRAIGHT);
    testExpectSdfTexel(field, width, 8, 7, -0.5, TEST_SDF_STRAIGHT);
    free(field);
}
