/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * smmucore - see smmucore.h
 *
 * The hypervisor of this phone turns the simple "bypass" route into "fault" (seen with Wi-Fi, MunchPcieSmmu.c).  A
 * context bank with translation switched off does the same job and is accepted.
 */
#include "smmucore.h"

#define CR0                 0x000U
#define CR0_OFF             (1U << 0)
#define CR0_EXTENDED_IDS    (1U << 3)
#define ID0                 0x020U
#define ID0_MATCHING        (1U << 27)
#define ID0_ENTRIES         0xFFU
#define ID1                 0x024U
#define ID1_BANKS           0xFFU
#define ID1_LARGE_PAGES     (1U << 31)
#define GFSR                0x048U
#define GFSYNR1             0x054U
#define MATCH(N)            (0x800U + (N) * 4U)
#define MATCH_VALID         (1U << 31)
#define ID_MASK             0x7FFFU
#define ROUTE(N)            (0xC00U + (N) * 4U)
#define ROUTE_TYPE(V)       (((V) >> 16) & 3U)
#define ROUTE_BANK(V)       ((V) & 0xFFU)
#define TYPE_BANK           0U
#define TYPE_BYPASS         1U
#define CBAR_ONE_STAGE      (1U << 16)
#define CBA2R               0x800U              // in the page of CBAR
#define CBA2R_WIDE          (1U << 0)           // 64-bit addresses
#define BANK_CONTROL        0x000U
#define CONTROL_TRANSLATE   (1U << 0)
#define CONTROL_GO_ON       (1U << 8)           // serve the device while an old fault is still recorded
#define BANK_TCR2           0x010U
#define TCR2_40_BITS        0x00038002U         // and bit 31 is not a sign
#define BANK_FSR            0x058U
#define BANK_FAR            0x060U
#define BANK_FSYNR0         0x068U
#define BANK_SIZE           0x1000U
#define NONE                0xFFFFFFFFU

typedef struct {
    uint32_t Entries;
    uint32_t Banks;
    uint32_t PageSize;
    uint32_t FirstBank;                         // offset
} LAYOUT;

static uint32_t Read(const SMMU_IO *Io, uint32_t Offset)
{
    return Io->Read(Io->Context, Offset);
}

static void Write(const SMMU_IO *Io, uint32_t Offset, uint32_t Value)
{
    Io->Write(Io->Context, Offset, Value);
}

static LAYOUT ReadLayout(const SMMU_IO *Io)
{
    uint32_t Id0 = Read(Io, ID0);
    uint32_t Id1 = Read(Io, ID1);
    LAYOUT   Layout;

    Layout.Entries = (Id0 & ID0_MATCHING) != 0 ? Id0 & ID0_ENTRIES : 0;
    Layout.Banks = Id1 & ID1_BANKS;
    Layout.PageSize = (Id1 & ID1_LARGE_PAGES) != 0 ? 0x10000U : 0x1000U;
    Layout.FirstBank = (2U << ((Id1 >> 28) & 7U)) * Layout.PageSize;
    return Layout;
}

static uint32_t BankOffset(const LAYOUT *Layout, uint32_t Bank)
{
    uint32_t Offset = Layout->FirstBank + Bank * Layout->PageSize;

    return Bank < Layout->Banks && Offset <= SMMU_REGISTERS - BANK_SIZE ? Offset : 0;
}

static bool Matches(uint32_t Match, uint32_t Stream)
{
    return (Match & MATCH_VALID) != 0 && ((Match ^ Stream) & ID_MASK & ~(Match >> 16)) == 0;
}

static bool BankIsUsed(const SMMU_IO *Io, const LAYOUT *Layout, uint32_t Bank)
{
    uint32_t I;

    for (I = 0; I < Layout->Entries; I++) {
        uint32_t Route = Read(Io, ROUTE(I));

        if ((Read(Io, MATCH(I)) & MATCH_VALID) != 0 && ROUTE_TYPE(Route) == TYPE_BANK && ROUTE_BANK(Route) == Bank) {
            return true;
        }
    }
    return false;
}

// The highest bank that nobody uses and that does not translate.
static uint32_t FindFreeBank(const SMMU_IO *Io, const LAYOUT *Layout)
{
    uint32_t Bank;

    for (Bank = Layout->Banks; Bank-- > 0;) {
        uint32_t Offset = BankOffset(Layout, Bank);

        if (Offset != 0 && !BankIsUsed(Io, Layout, Bank) && (Read(Io, Offset) & CONTROL_TRANSLATE) == 0) {
            return Bank;
        }
    }
    return NONE;
}

static bool PrepareBank(const SMMU_IO *Io, const LAYOUT *Layout, uint32_t Bank)
{
    uint32_t Offset = BankOffset(Layout, Bank);
    uint32_t Wide = Layout->PageSize + CBA2R + Bank * 4U;

    Write(Io, Offset + BANK_CONTROL, CONTROL_GO_ON);
    Write(Io, Layout->PageSize + Bank * 4U, CBAR_ONE_STAGE);
    Write(Io, Wide, CBA2R_WIDE);
    Write(Io, Offset + BANK_TCR2, TCR2_40_BITS);
    Write(Io, Offset + BANK_FSR, Read(Io, Offset + BANK_FSR));      // write 1 to clear
    return (Read(Io, Offset + BANK_CONTROL) & CONTROL_TRANSLATE) == 0 && (Read(Io, Wide) & CBA2R_WIDE) != 0;
}

static bool AlreadyPasses(const SMMU_IO *Io, const LAYOUT *Layout, SMMU_PASS *Pass)
{
    if (ROUTE_TYPE(Pass->OldRoute) == TYPE_BYPASS) {
        return true;
    }
    if (ROUTE_TYPE(Pass->OldRoute) != TYPE_BANK) {
        return false;
    }
    Pass->BankOffset = BankOffset(Layout, ROUTE_BANK(Pass->OldRoute));
    return Pass->BankOffset != 0 && (Read(Io, Pass->BankOffset) & CONTROL_TRANSLATE) == 0;
}

// Finds the entry of the stream, or a free one.  False if the stream has no single entry of its own.
static bool FindEntry(const SMMU_IO *Io, const LAYOUT *Layout, uint32_t Stream, SMMU_PASS *Pass, bool *Exists)
{
    uint32_t Free = NONE;
    uint32_t Found = NONE;
    uint32_t I;

    for (I = 0; I < Layout->Entries; I++) {
        uint32_t Match = Read(Io, MATCH(I));

        if ((Match & MATCH_VALID) == 0) {
            Free = I;
        } else if (Matches(Match, Stream)) {
            if (Found != NONE) {
                return false;
            }
            Found = I;
        }
    }
    *Exists = Found != NONE;
    Pass->Entry = *Exists ? Found : Free;
    if (Pass->Entry == NONE) {
        return false;
    }
    Pass->OldMatch = Read(Io, MATCH(Pass->Entry));
    Pass->OldRoute = Read(Io, ROUTE(Pass->Entry));
    return true;
}

bool SmmuAllow(const SMMU_IO *Io, uint32_t Stream, SMMU_PASS *Pass)
{
    static const SMMU_PASS Nothing = { false, 0, 0, 0, 0 };
    LAYOUT                 Layout = ReadLayout(Io);
    uint32_t               Control = Read(Io, CR0);
    uint32_t               Bank;
    bool                   Exists;

    *Pass = Nothing;
    if ((Control & CR0_OFF) != 0) {
        return true;
    }
    if ((Control & CR0_EXTENDED_IDS) != 0 || !FindEntry(Io, &Layout, Stream, Pass, &Exists)) {
        return false;
    }
    if (Exists && AlreadyPasses(Io, &Layout, Pass)) {
        return true;
    }
    if (Exists && (Pass->OldMatch & (ID_MASK << 16)) != 0) {
        return false;                                               // shared with other devices
    }
    Bank = FindFreeBank(Io, &Layout);
    if (Bank == NONE || !PrepareBank(Io, &Layout, Bank)) {
        return false;
    }
    // Route first, then make the entry valid, so the device never meets a half-written entry.
    Pass->BankOffset = BankOffset(&Layout, Bank);
    Pass->Changed = true;
    Write(Io, ROUTE(Pass->Entry), (TYPE_BANK << 16) | Bank);
    Write(Io, MATCH(Pass->Entry), MATCH_VALID | Stream);
    if (Read(Io, MATCH(Pass->Entry)) == (MATCH_VALID | Stream) &&
        ROUTE_TYPE(Read(Io, ROUTE(Pass->Entry))) == TYPE_BANK && ROUTE_BANK(Read(Io, ROUTE(Pass->Entry))) == Bank) {
        return true;
    }
    SmmuRestore(Io, Pass);
    Pass->Changed = false;
    return false;
}

void SmmuRestore(const SMMU_IO *Io, const SMMU_PASS *Pass)
{
    if (!Pass->Changed) {
        return;
    }
    if ((Pass->OldMatch & MATCH_VALID) == 0) {
        Write(Io, MATCH(Pass->Entry), Pass->OldMatch);
    }
    Write(Io, ROUTE(Pass->Entry), Pass->OldRoute);
}

SMMU_FAULT SmmuFault(const SMMU_IO *Io, const SMMU_PASS *Pass)
{
    SMMU_FAULT Fault = { 0, 0, 0, 0, 0, 0 };

    if (Pass->BankOffset != 0) {
        Fault.Status = Read(Io, Pass->BankOffset + BANK_FSR);
        Fault.AddressLow = Read(Io, Pass->BankOffset + BANK_FAR);
        Fault.AddressHigh = Read(Io, Pass->BankOffset + BANK_FAR + 4U);
        Fault.Syndrome = Read(Io, Pass->BankOffset + BANK_FSYNR0);
    }
    Fault.GlobalStatus = Read(Io, GFSR);
    Fault.GlobalStream = Read(Io, GFSYNR1);
    return Fault;
}
