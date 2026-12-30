/* Host test of smemcore.c */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "smemcore.h"

#define TEST_SIZE  0x4000U
#define PART_AT    0x1000U
#define PART_SIZE  0x1000U
#define TOC_AT     (TEST_SIZE - 0x1000U)

static uint8_t mMemory[TEST_SIZE] __attribute__((aligned(16)));
static SMEM    mSmem = { mMemory, TEST_SIZE };

static void Reset(void)
{
    memset(mMemory, 0, sizeof(mMemory));
    memcpy(mMemory + TOC_AT, "$TOC", 4);
    SmemWrite32(&mSmem, TOC_AT + 4, 1);
    SmemWrite32(&mSmem, TOC_AT + 8, 2);
    SmemWrite32(&mSmem, TOC_AT + 32 + 12, 1U << 16);              // hosts 0-1, unused
    SmemWrite32(&mSmem, TOC_AT + 80, PART_AT);
    SmemWrite32(&mSmem, TOC_AT + 84, PART_SIZE);
    SmemWrite32(&mSmem, TOC_AT + 92, 2U << 16);                   // hosts 0-2
    SmemWrite32(&mSmem, TOC_AT + 96, 64);
    memcpy(mMemory + PART_AT, "$PRT", 4);
    SmemWrite32(&mSmem, PART_AT + 4, 2U << 16);
    SmemWrite32(&mSmem, PART_AT + 8, PART_SIZE);
    SmemWrite32(&mSmem, PART_AT + 12, 32);
    SmemWrite32(&mSmem, PART_AT + 16, PART_SIZE);
}

static void CreatesAndFindsItems(void)
{
    SMEM_ITEM First, Second, Again;

    Reset();
    First = SmemCreate(&mSmem, 0, 2, 429, 21);
    Second = SmemCreate(&mSmem, 0, 2, 479, 0x400);
    assert(First.Offset == PART_AT + 32 + 16 && First.Size == 21);
    assert(Second.Offset == First.Offset + 24 + 16);
    Again = SmemFind(&mSmem, 2, 0, 479);
    assert(Again.Offset == Second.Offset && Again.Size == 0x400);
    Again = SmemCreate(&mSmem, 0, 2, 429, 21);
    assert(Again.Offset == First.Offset);
    assert(SmemFind(&mSmem, 0, 2, 480).Offset == 0);
    assert(SmemFind(&mSmem, 0, 5, 429).Offset == 0);
}

static void FindsCachedItems(void)
{
    uint32_t Header = PART_AT + PART_SIZE - 64;

    Reset();
    SmemWrite32(&mSmem, PART_AT + 16, PART_SIZE - 64 - 128);
    SmemWrite32(&mSmem, Header, 0xA5A5U | (480U << 16));
    SmemWrite32(&mSmem, Header + 4, 128);
    SmemWrite32(&mSmem, Header + 8, 8);
    SMEM_ITEM Item = SmemFind(&mSmem, 0, 2, 480);
    assert(Item.Offset == Header - 128 && Item.Size == 120);
    SmemWrite32(&mSmem, Header + 4, 0x2000);                      // larger than the partition
    assert(SmemFind(&mSmem, 0, 2, 480).Offset == 0);
}

static void RefusesDamagedMemory(void)
{
    Reset();
    assert(SmemCreate(&mSmem, 0, 2, 1, PART_SIZE).Offset == 0);   // does not fit
    (void)SmemCreate(&mSmem, 0, 2, 1, 8);
    SmemWrite32(&mSmem, PART_AT + 32, 0);                         // canary gone
    assert(SmemFind(&mSmem, 0, 2, 1).Offset == 0);
    assert(SmemCreate(&mSmem, 0, 2, 2, 8).Offset == 0);
    Reset();
    (void)SmemCreate(&mSmem, 0, 2, 1, 8);
    SmemWrite32(&mSmem, PART_AT + 36, 0xFFFFFFF8U);               // size would wrap
    assert(SmemFind(&mSmem, 0, 2, 1).Offset == 0);
    Reset();
    SmemWrite32(&mSmem, TOC_AT + 84, 0xFFFFF000U);                // partition outside SMEM
    assert(SmemFind(&mSmem, 0, 2, 1).Offset == 0);
    Reset();
    mMemory[TOC_AT] = 0;
    assert(SmemFind(&mSmem, 0, 2, 1).Offset == 0);
}

int main(void)
{
    CreatesAndFindsItems();
    FindsCachedItems();
    RefusesDamagedMemory();
    puts("smemcore: ok");
    return 0;
}
