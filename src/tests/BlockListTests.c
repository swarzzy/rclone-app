Test(BlockListLayout)
{
    BlockAllocator blocks = mmCreateBlockAllocator(Kilobytes(64), Megabytes(1), testGetPageSize());
    BlockList list = blCreate(&blocks, 32, 8);
    ExpectEq(list.dataShift, 11);
    ExpectEq(list.dataMask, 2047);
    ExpectEq(list.addressShift, 13);
    ExpectEq(list.addressMask, 8191);

    list = blCreate(&blocks, 33, 16);
    ExpectEq(list.stride, 48);
    ExpectEq(list.dataShift, 10);
    ExpectEq(list.dataMask, 1023);
    ExpectEq(blocks.blockCount, 0);
    mmReleaseBlockAllocator(&blocks);
}

Test(BlockListAddressBoundary)
{
    uptr pageSize = testGetPageSize();
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, Megabytes(8), pageSize);
    BlockList list = blCreate(&blocks, pageSize / 2 - 1, 64);
    ExpectEq(list.dataShift, 1);
    u64 boundary = 2 * (pageSize / sizeof(void*));
    for (u64 i = 0; i <= boundary; i += 1)
    {
        u64* slot = blAppend(&list);
        Require(slot);
        ExpectEq((uptr)slot % 64, 0);
        *slot = i;
    }
    Expect(list.top[1]);
    u64* inserted = blInsertShift(&list, 0);
    Require(inserted);
    *inserted = 99;
    for (u64 i = 0; i <= boundary; i += 1)
    {
        Require(*(u64*)blGet(&list, i + 1) == i);
    }
    blRemoveShift(&list, 0);
    blRemoveFlip(&list, boundary);
    blRelease(&list);
    Expect(!list.top[1]);
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 1 + boundary / 2);
    for (u64 i = 0; i < boundary; i += 1)
    {
        Require(*(u64*)blGet(&list, i) == i);
    }
    blClear(&list);
    blRelease(&list);
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 0);
    mmReleaseBlockAllocator(&blocks);
}

Test(BlockListEdits)
{
    uptr pageSize = testGetPageSize();
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, Megabytes(1), pageSize);
    BlockList list = blCreate(&blocks, pageSize / 4, 8);
    for (u64 index = 0; index <= 12; index += 1)
    {
        blClear(&list);
        blAddMany(&list, 12);
        Require(list.count == 12);
        for (u64 i = 0; i < 12; i += 1)
        {
            memset(blGet(&list, i), (i32)i, list.stride);
        }
        u8* slot = blInsertShift(&list, index);
        Require(slot && slot == blGet(&list, index));
        memset(slot, 99, list.stride);
        ExpectEq(list.count, 13);
        for (u64 i = 0; i < 13; i += 1)
        {
            u8* data = blGet(&list, i);
            ExpectEq(data[list.stride - 1], i == index ? 99 : i - (i > index));
        }
        blRemoveShift(&list, index);
        ExpectEq(list.count, 12);
        for (u64 i = 0; i < 12; i += 1)
        {
            ExpectEq(*(u8*)blGet(&list, i), i);
        }
        u8* last = blAppend(&list);
        Require(last);
        *last = 55;
        blRemoveFlip(&list, index);
        ExpectEq(list.count, 12);
        for (u64 i = 0; i < 12; i += 1)
        {
            ExpectEq(*(u8*)blGet(&list, i), i == index ? 55 : i);
        }
    }
    mmReleaseBlockAllocator(&blocks);
}

Test(BlockListGrowth)
{
    uptr pageSize = testGetPageSize();
    BlockAllocator blocks = mmCreateBlockAllocator(pageSize, pageSize, pageSize);
    BlockList list = blCreate(&blocks, pageSize, 8);
    Expect(!blAppend(&list));
    ExpectEq(list.count, 0);
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 0);
    mmReleaseBlockAllocator(&blocks);

    blocks = mmCreateBlockAllocator(pageSize, 4 * pageSize, pageSize);
    list = blCreate(&blocks, pageSize, 8);
    // NOTE: Reuse dirty memory for the address block. Only the first pointer is needed.
    u8* address = mmBlockAlloc(&blocks);
    void* data = mmBlockAlloc(&blocks);
    Require(address && data);
    memset(address, 0xAB, pageSize);
    mmBlockFree(&blocks, address);
    mmBlockFree(&blocks, data);
    blAddMany(&list, 1);
    Require((u8*)list.top[0] == address);
    ExpectEq(address[pageSize - 1], 0xAB);
    Require(list.count == 1);
    u8* first = blGet(&list, 0);
    *first = 42;
    blAddMany(&list, 3);
    ExpectEq(list.count, 1);
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 2);
    blAddMany(&list, 2);
    ExpectEq(list.count, 3);
    Expect(!blAppend(&list));
    Expect(!blInsertShift(&list, 0));
    ExpectEq(list.count, 3);
    ExpectEq(*first, 42);
    blClear(&list);
    ExpectEq(list.count, 0);
    ExpectEq(blocks.blockCount, 4);
    Expect(!blocks.freeList);
    Expect(blAppend(&list) == first);
    ExpectEq(*first, 42);
    blRelease(&list);
    Expect(!list.top[0][1]);
    mmBlocksPurge(&blocks);
    ExpectEq(blocks.blockCount, 2);
    mmReleaseBlockAllocator(&blocks);
}
