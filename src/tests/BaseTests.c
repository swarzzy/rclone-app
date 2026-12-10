// Demo tests: they check Base.h and show how Expect, ExpectEq and Require read.

Test(BaseArrayCount)
{
    u32 a[7] = {0};
    ExpectEq(ArrayCount(a), 7);

    struct { u8 x; u64 y; } b[3] = {0};
    ExpectEq(ArrayCount(b), 3);
}

Test(BaseSizeMacros)
{
    ExpectEq(Kilobytes(1), 1024);
    ExpectEq(Megabytes(3), 3 * 1024 * 1024);
    // NOTE: The shift is done in u64, so sizes past 4 GB don't wrap.
    ExpectEq(Megabytes(4096), 4294967296ll);
}

Test(DemoRequire)
{
    u32 values[] = {5, 7, 9};
    u32* found = 0;
    for (u32 i = 0; i < ArrayCount(values); i += 1)
    {
        if (values[i] == 7)
        {
            found = &values[i];
        }
    }

    // Stops the test here if nothing was found, so the next line never reads through a null pointer.
    Require(found);
    ExpectEq(found - values, 1);
}
