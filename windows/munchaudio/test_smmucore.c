/* Host test of smmucore.c with a simulated SMMU that turns "bypass" into "fault", as the phone's does */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "smmucore.h"

#define STREAM  0x1801U
#define VALID   0x80000000U
#define BANKS   60U
#define BANK(N) (0x80000U + (N) * 0x1000U)

typedef struct {
    uint32_t Reg[SMMU_REGISTERS / 4];
    bool     RefuseRoute;
    bool     Written;
} SMMU;

static SMMU mSmmu;

static uint32_t Read(void *Context, uint32_t Offset)
{
    SMMU *Smmu = Context;

    assert(Offset < SMMU_REGISTERS && Offset % 4 == 0);
    return Smmu->Reg[Offset / 4];
}

static void Write(void *Context, uint32_t Offset, uint32_t Value)
{
    SMMU *Smmu = Context;

    assert(Offset < SMMU_REGISTERS && Offset % 4 == 0);
    Smmu->Written = true;
    if (Offset >= BANK(0) && Offset % 0x1000 == 0x58) {
        Smmu->Reg[Offset / 4] &= ~Value;
        return;
    }
    if (Offset >= 0xC00 && Offset < 0x1000 && (Smmu->RefuseRoute || ((Value >> 16) & 3) == 1)) {
        Value = 0x200FF;
    }
    Smmu->Reg[Offset / 4] = Value;
}

static const SMMU_IO Io = { &mSmmu, Read, Write };

static void Entry(uint32_t Index, uint32_t Match, uint32_t Route)
{
    mSmmu.Reg[(0x800 + Index * 4) / 4] = Match;
    mSmmu.Reg[(0xC00 + Index * 4) / 4] = Route;
}

// 8 entries: the screen in entry 0 with bank 0 (translating), Wi-Fi in entry 7 with the last bank.
static void Fresh(void)
{
    memset(&mSmmu, 0, sizeof(mSmmu));
    mSmmu.Reg[0x20 / 4] = (1U << 27) | 8;
    mSmmu.Reg[0x24 / 4] = (6U << 28) | BANKS;                       // 128 pages before the banks
    Entry(0, VALID | (0x402U << 16) | 0x820, 0);
    mSmmu.Reg[BANK(0) / 4] = 1;
    Entry(7, VALID | 0x1C01, BANKS - 1);
}

static uint32_t Match(uint32_t Index) { return mSmmu.Reg[(0x800 + Index * 4) / 4]; }
static uint32_t Route(uint32_t Index) { return mSmmu.Reg[(0xC00 + Index * 4) / 4]; }

static void CheckOthersUntouched(void)
{
    assert(Match(0) == (VALID | (0x402U << 16) | 0x820) && Route(0) == 0 && mSmmu.Reg[BANK(0) / 4] == 1);
    assert(Match(7) == (VALID | 0x1C01) && Route(7) == BANKS - 1);
}

static void TestNewEntry(void)
{
    SMMU_PASS  Pass;
    SMMU_FAULT Fault;

    Fresh();
    mSmmu.Reg[(BANK(BANKS - 2) + 0x58) / 4] = 2;                    // an old fault
    assert(SmmuAllow(&Io, STREAM, &Pass) && Pass.Changed && Pass.Entry == 6);
    assert(Match(6) == (VALID | STREAM) && Route(6) == BANKS - 2);  // not the bank of Wi-Fi
    assert(mSmmu.Reg[BANK(BANKS - 2) / 4] == 0x100 && mSmmu.Reg[(0x1800 + (BANKS - 2) * 4) / 4] == 1);
    Fault = SmmuFault(&Io, &Pass);
    assert(Fault.Status == 0 && Fault.GlobalStatus == 0);
    mSmmu.Reg[(BANK(BANKS - 2) + 0x58) / 4] = 2;
    mSmmu.Reg[(BANK(BANKS - 2) + 0x60) / 4] = 0xFE000000;
    Fault = SmmuFault(&Io, &Pass);
    assert(Fault.Status == 2 && Fault.AddressLow == 0xFE000000);
    CheckOthersUntouched();
    SmmuRestore(&Io, &Pass);
    assert(Match(6) == 0 && Route(6) == 0);
    CheckOthersUntouched();
}

static void TestExistingEntry(void)
{
    SMMU_PASS Pass;

    Fresh();                                                        // someone translates for this stream: take over
    Entry(3, VALID | STREAM, 5);
    mSmmu.Reg[BANK(5) / 4] = 1;
    assert(SmmuAllow(&Io, STREAM, &Pass) && Pass.Changed && Pass.Entry == 3 && Route(3) == BANKS - 2);
    SmmuRestore(&Io, &Pass);
    assert(Match(3) == (VALID | STREAM) && Route(3) == 5 && mSmmu.Reg[BANK(5) / 4] == 1);

    Fresh();                                                        // already passes: change nothing
    Entry(3, VALID | STREAM, 5);
    assert(SmmuAllow(&Io, STREAM, &Pass) && !Pass.Changed && !mSmmu.Written);
    SmmuRestore(&Io, &Pass);
    assert(!mSmmu.Written);

    Fresh();                                                        // the entry also covers other devices
    Entry(3, VALID | (0xFU << 16) | 0x1800, 5);
    mSmmu.Reg[BANK(5) / 4] = 1;
    assert(!SmmuAllow(&Io, STREAM, &Pass) && !mSmmu.Written);

    Fresh();                                                        // two entries match: a fault by design
    Entry(3, VALID | STREAM, 5);
    Entry(4, VALID | STREAM, 5);
    assert(!SmmuAllow(&Io, STREAM, &Pass) && !mSmmu.Written);
}

static void TestRefusals(void)
{
    SMMU_PASS Pass;
    uint32_t  I;

    Fresh();                                                        // the hypervisor refuses: everything back
    mSmmu.RefuseRoute = true;
    assert(!SmmuAllow(&Io, STREAM, &Pass) && !Pass.Changed && Match(6) == 0);
    CheckOthersUntouched();

    Fresh();                                                        // no free entry
    for (I = 1; I < 7; I++) {
        Entry(I, VALID | (0x100 + I), 1);
    }
    assert(!SmmuAllow(&Io, STREAM, &Pass) && !mSmmu.Written);

    Fresh();                                                        // no free bank
    for (I = 0; I < BANKS; I++) {
        mSmmu.Reg[BANK(I) / 4] = 1;
    }
    assert(!SmmuAllow(&Io, STREAM, &Pass) && !mSmmu.Written);

    Fresh();                                                        // unknown kind of matching
    mSmmu.Reg[0] = 1U << 3;
    assert(!SmmuAllow(&Io, STREAM, &Pass) && !mSmmu.Written);

    Fresh();                                                        // switched off: every device passes
    mSmmu.Reg[0] = 1;
    assert(SmmuAllow(&Io, STREAM, &Pass) && !Pass.Changed && !mSmmu.Written);
}

int main(void)
{
    TestNewEntry();
    TestExistingEntry();
    TestRefusals();
    puts("smmucore: ok");
    return 0;
}
