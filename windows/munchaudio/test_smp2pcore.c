/* Host test of smp2pcore.c */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "smp2pcore.h"

#define TEST_SIZE  0x4000U
#define PART_AT    0x1000U
#define TOC_AT     (TEST_SIZE - 0x1000U)

static uint8_t mMemory[TEST_SIZE] __attribute__((aligned(16)));
static SMEM    mSmem = { mMemory, TEST_SIZE };

static void Reset(void)
{
    memset(mMemory, 0, sizeof(mMemory));
    memcpy(mMemory + TOC_AT, "$TOC", 4);
    SmemWrite32(&mSmem, TOC_AT + 4, 1);
    SmemWrite32(&mSmem, TOC_AT + 8, 1);
    SmemWrite32(&mSmem, TOC_AT + 32, PART_AT);
    SmemWrite32(&mSmem, TOC_AT + 36, 0x1000);
    SmemWrite32(&mSmem, TOC_AT + 44, 2U << 16);
    memcpy(mMemory + PART_AT, "$PRT", 4);
    SmemWrite32(&mSmem, PART_AT + 8, 0x1000);
    SmemWrite32(&mSmem, PART_AT + 12, 32);
    SmemWrite32(&mSmem, PART_AT + 16, 0x1000);
}

static uint32_t AddTheirs(uint32_t Version, uint32_t State)
{
    uint32_t At = SmemCreate(&mSmem, 0, 2, SMP2P_ITEM_THEIRS, 340).Offset;

    assert(At != 0);
    SmemWrite32(&mSmem, At + 4, Version);
    SmemWrite32(&mSmem, At + 12, 16 | (2U << 16));
    memcpy(mMemory + At + 20, "rdbg", 5);
    memcpy(mMemory + At + 40, "slave-kernel", 13);
    SmemWrite32(&mSmem, At + 56, State);
    memcpy(mMemory + At, "$SMP", 4);
    return At;
}

static void TestIsUp(void)
{
    assert(!Smp2pIsUp(0) && !Smp2pIsUp(ADSP_READY));
    assert(!Smp2pIsUp(ADSP_HANDOVER));                                  // seen on munch: ready came a moment later
    assert(Smp2pIsUp(ADSP_READY | ADSP_HANDOVER));
    assert(!Smp2pIsUp(ADSP_READY | ADSP_HANDOVER | ADSP_CRASHED));
    assert(!Smp2pIsUp(ADSP_READY | ADSP_HANDOVER | ADSP_STOPPED));
}

int main(void)
{
    SMP2P Link;

    TestIsUp();
    Reset();
    assert(Smp2pStart(&Link, &mSmem));
    assert(memcmp(mMemory + Link.Ours, "$SMP\x01\x01\0\0\0\0\x02\0\x10\0\x01\0\0\0\0\0master-kernel\0\0\0\0\0\0\0", 40) == 0);
    assert(Smp2pState(&Link) == 0 && !Smp2pPoll(&Link));

    uint32_t At = AddTheirs(1U | (1U << 8), ADSP_READY | ADSP_HANDOVER);
    assert(Smp2pState(&Link) == (ADSP_READY | ADSP_HANDOVER));
    assert(!Smp2pPoll(&Link));
    SmemWrite32(&mSmem, At + 16, 1);                                    // restart done
    assert(Smp2pPoll(&Link) && SmemRead32(&mSmem, Link.Ours + 16) == 2);
    assert(!Smp2pPoll(&Link));
    SmemWrite32(&mSmem, At + 16, 0);
    assert(Smp2pPoll(&Link) && SmemRead32(&mSmem, Link.Ours + 16) == 0);
    Smp2pRequestStop(&Link);
    assert(SmemRead32(&mSmem, Link.Ours + 36) == 1);

    SmemWrite32(&mSmem, At + 56, ADSP_READY | ADSP_STOPPED);            // switched off, then started again
    Smp2pForget(&Link);
    assert(Smp2pState(&Link) == 0 && memcmp(mMemory + At + 40, "slave-kernel", 13) == 0);
    assert(Smp2pStart(&Link, &mSmem) && SmemRead32(&mSmem, Link.Ours + 36) == 0);
    SmemWrite32(&mSmem, At + 56, ADSP_READY);
    assert(Smp2pState(&Link) == ADSP_READY);

    Reset();                                                            // without the handshake
    Smp2pForget(&Link);                                                 // nothing there: nothing happens
    assert(Smp2pStart(&Link, &mSmem));
    At = AddTheirs(1, 0);
    SmemWrite32(&mSmem, At + 16, 1);
    assert(!Smp2pPoll(&Link) && SmemRead32(&mSmem, Link.Ours + 4) == 1);

    Reset();                                                            // unknown version
    assert(Smp2pStart(&Link, &mSmem));
    (void)AddTheirs(2, 0);
    assert(!Smp2pPoll(&Link) && !Link.Agreed);

    memset(mMemory, 0, sizeof(mMemory));
    assert(!Smp2pStart(&Link, &mSmem));
    puts("smp2pcore: ok");
    return 0;
}
