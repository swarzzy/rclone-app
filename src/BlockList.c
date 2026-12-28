#include "BlockList.h"

#include <string.h>

static u32 blGetShift(uptr count)
{
    u32 shift = 0;
    while (count > 1)
    {
        count >>= 1;
        shift += 1;
    }
    return shift;
}

BlockList blCreate(BlockAllocator* blocks, uptr elementSize, uptr elementAlignment)
{
    BlockList list = {0};
    list.blocks = blocks;
    if (!blocks->blockSize)
    {
        return list;
    }

    Assert(elementSize && elementSize <= blocks->blockSize);
    Assert(elementAlignment && !(elementAlignment & (elementAlignment - 1)));
    Assert(elementAlignment <= blocks->blockSize && (uptr)blocks->base % elementAlignment == 0);

    // NOTE: Round up to a multiple of the alignment so every slot starts aligned.
    list.stride = (elementSize + elementAlignment - 1) & ~(elementAlignment - 1);

    // NOTE: Floor log2 keeps the largest power of two that fits in each block.
    // The low dataShift bits select an element, the next addressShift bits its data block.
    // The remaining bits index top. Any unused tail of a block stays empty.
    list.dataShift = blGetShift(blocks->blockSize / list.stride);
    list.addressShift = blGetShift(blocks->blockSize / sizeof(void*));
    list.dataMask = ((u64)1 << list.dataShift) - 1;
    list.addressMask = ((u64)1 << list.addressShift) - 1;
    return list;
}

void* blGet(BlockList* list, u64 index)
{
    Assert(index < list->count);
    u64 block = index >> list->dataShift;
    u8** address = list->top[block >> list->addressShift];
    u8* data = address[block & list->addressMask];
    return data + (index & list->dataMask) * list->stride;
}

// Keep the first dataBlockCount blocks. A failed growth rolls back to the old allocation,
// which can include empty blocks kept by blClear.
static void blReleaseAfter(BlockList* list, u64 dataBlockCount)
{
    while (list->dataBlockCount > dataBlockCount)
    {
        list->dataBlockCount -= 1;
        u64 block = list->dataBlockCount;
        u64 topIndex = block >> list->addressShift;
        u64 slot = block & list->addressMask;
        u8** address = list->top[topIndex];
        mmBlockFree(list->blocks, address[slot]);
        address[slot] = 0;
        // NOTE: We free from the end, so removing slot zero empties this address block.
        if (!slot)
        {
            mmBlockFree(list->blocks, address);
            list->top[topIndex] = 0;
        }
    }
}

void blAddMany(BlockList* list, u64 count)
{
    if (!count || !list->blocks->base)
    {
        return;
    }

    u64 newCount = list->count + count;
    u64 lastBlock = (newCount - 1) >> list->dataShift;
    if (newCount < list->count || (lastBlock >> list->addressShift) >= BL_TOP_COUNT)
    {
        InvalidPath;
        return;
    }

    u64 previousBlockCount = list->dataBlockCount;
    while (list->dataBlockCount <= lastBlock)
    {
        u64 block = list->dataBlockCount;
        u64 topIndex = block >> list->addressShift;
        u8* data = mmBlockAlloc(list->blocks);
        if (!data)
        {
            blReleaseAfter(list, previousBlockCount);
            return;
        }
        if (!list->top[topIndex])
        {
            u8** address = mmBlockAlloc(list->blocks);
            if (!address)
            {
                mmBlockFree(list->blocks, data);
                blReleaseAfter(list, previousBlockCount);
                return;
            }
            // NOTE: Only slots below dataBlockCount are read. Each is written as its block is added.
            list->top[topIndex] = address;
        }
        list->top[topIndex][block & list->addressMask] = data;
        list->dataBlockCount += 1;
    }

    list->count = newCount;
}

void* blAppend(BlockList* list)
{
    u64 index = list->count;
    if ((index >> list->dataShift) < list->dataBlockCount)
    {
        list->count += 1;
    }
    else
    {
        blAddMany(list, 1);
        if (list->count == index)
        {
            return 0;
        }
    }
    return blGet(list, index);
}

void* blInsertShift(BlockList* list, u64 index)
{
    Assert(index <= list->count);

    u64 end = list->count;
    void* lastSlot = blAppend(list);
    if (!lastSlot)
    {
        return 0;
    }

    while (end > index)
    {
        u64 start = end & ~list->dataMask;
        if (start < index)
        {
            start = index;
        }
        if (end > start)
        {
            u8* data = blGet(list, start);
            memmove(data + list->stride, data, (end - start) * list->stride);
        }
        if (start > index)
        {
            void* startSlot = blGet(list, start);
            void* previousSlot = blGet(list, start - 1);
            memcpy(startSlot, previousSlot, list->stride);
            start -= 1;
        }
        end = start;
    }
    return blGet(list, index);
}

void blRemoveShift(BlockList* list, u64 index)
{
    Assert(index < list->count);

    u64 last = list->count - 1;
    while (index < last)
    {
        u64 end = index | list->dataMask;
        if (end > last)
        {
            end = last;
        }
        if (end > index)
        {
            u8* data = blGet(list, index);
            memmove(data, data + list->stride, (end - index) * list->stride);
        }
        if (end < last)
        {
            void* endSlot = blGet(list, end);
            void* nextSlot = blGet(list, end + 1);
            memcpy(endSlot, nextSlot, list->stride);
            end += 1;
        }
        index = end;
    }
    list->count = last;
}

void blRemoveFlip(BlockList* list, u64 index)
{
    Assert(index < list->count);
    u64 last = list->count - 1;
    if (index != last)
    {
        void* removedSlot = blGet(list, index);
        void* lastSlot = blGet(list, last);
        memcpy(removedSlot, lastSlot, list->stride);
    }
    list->count = last;
}

void blClear(BlockList* list)
{
    list->count = 0;
}

void blRelease(BlockList* list)
{
    u64 usedBlockCount = list->count ? 1 + ((list->count - 1) >> list->dataShift) : 0;
    blReleaseAfter(list, usedBlockCount);
}
