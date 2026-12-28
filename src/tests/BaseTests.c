// Demo tests: they check Base.h and show how Expect, ExpectEq and Require read.

Test(BaseArrayCount)
{
    u32 values[7] = {0};
    ExpectEq(ArrayCount(values), 7);

    struct
    {
        u8 small;
        u64 big;
    } pairs[3] = {0};
    ExpectEq(ArrayCount(pairs), 3);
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
    u32* foundValue = 0;
    for (u32 i = 0; i < ArrayCount(values); i += 1)
    {
        if (values[i] == 7)
        {
            foundValue = &values[i];
        }
    }

    // Stops the test here if nothing was found, so the next line never reads through a null pointer.
    Require(foundValue);
    ExpectEq(foundValue - values, 1);
}
