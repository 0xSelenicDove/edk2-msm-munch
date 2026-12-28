/*
 * munchpeek core.  Reads only.
 *
 * Order of the checks matters: reading an unpowered or unclocked block can freeze the phone.
 *   1. GCC (always on) says whether the PCIe controller has power and clocks.
 *   2. Only then the root port, PARF and SMMU are read.
 *   3. The Wi-Fi chip is read only while the link is up, and not while its driver may be resetting it.
 */
#include "peekcore.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

// GCC (offsets from 0x00100000)
#define GCC_PCIE0_GDSCR     0x6B004U
#define GDSC_POWERED        0x80000000U
#define CBCR_OFF            0x80000000U
#define CBCR_HW_GATED       0x00000002U

// PCI configuration space; the PCIe capability is at 0x70 in both devices
#define CFG_ID              0x00U
#define CFG_COMMAND         0x04U
#define COMMAND_MEMORY      0x2U
#define CFG_LINK_STATUS     0x80U
#define LINK_ACTIVE         0x20000000U
#define CFG_SNAPSHOT_SIZE   0x300U
#define CFG_BAR0            0x10U
#define CFG_BAR1            0x14U
#define CFG_POWER           0x44U                 // bits 1:0 = 0: fully on
#define NO_ANSWER           0xFFFFFFFFU

// The chip's own registers (MHI and the boot ROM's download interface), without the doorbells behind them
#define BAR_DUMP_SIZE       0x300U
#define BAR_ALIGNMENT       0x100000U
#define PCIE_MEMORY_START   0x60300000U           // the PCIe memory window
#define PCIE_MEMORY_LAST    0x63FFFFFFU

// SMMU
#define SMMU_ID0            0x020U
#define SMMU_ID1            0x024U
#define SMMU_SMR(n)         (0x800U + (n) * 4U)
#define SMMU_S2CR(n)        (0xC00U + (n) * 4U)
#define SMR_VALID           0x80000000U
#define SMR_ID_MASK         0x7FFFU
#define STREAM_WIFI         0x1C01U
#define S2CR_TYPE(v)        (((v) >> 16) & 3U)
#define NO_ENTRY            0xFFFFFFFFU
#define CB_FSR              0x58U                 // context bank: fault status, address, syndrome
#define CB_FAR              0x60U
#define CB_FSYNR0           0x68U

#define MAX_ITEMS           220U
#define MAX_CHANGES         40U                   // per register
#define MAX_MEMORY_LINES    60U
#define CHIP_POLL_US        5000ULL

typedef struct {
    PEEK_REGION Region;
    U32         Offset;
    U32         Value;
    U32         Changes;
} ITEM;

static const char *const mRegionNames[RegionCount] = { "gcc", "parf", "rp", "chip", "smmu", "bar" };

static const U32 mGccOffsets[] = {
    GCC_PCIE0_GDSCR, 0x6B010, 0x6B014, 0x6B01C, 0x6B024, 0x6B028, 0x6B02C,   // power, controller clocks
    0x52008, 0x6F02C, 0x8C004, 0x8D058, 0x9000C                              // votes, refgen, clkref, TBUs
};
// Without these the controller does not answer: slv_q2a, slv_axi, mstr_axi, cfg_ahb
static const U32 mNeededClocks[] = { 0x6B010, 0x6B014, 0x6B01C, 0x6B024 };

static const U32 mParfOffsets[] = {
    0x000, 0x040, 0x174, 0x1A8, 0x1B0, 0x1000,   // sys_ctrl, phy_ctrl, mhi clock, axi halt, ltssm, type
    0x2C00, 0x2054                               // stream table: configuration and the Wi-Fi chip's entry
};
static const U32 mSmmuOffsets[] = { 0x000, 0x040, 0x048, 0x050, 0x054 };     // CR0, fault address, status, syndromes
static const U32 mRootPortExtra[] = { 0x728, 0x72C, 0xF28 };                 // LTSSM state, link status

// Chip snapshots, counted from the moment Windows switches the chip on.  In two measured runs its driver resets the
// chip 237-333, 2277-2370 and 4317-4410 ms after that and each download fails 230 ms later, so these moments are safe.
static const U64 mSnapshotUs[] = { 50000, 900000, 1500000 };
#define FIRST_IDLE_SNAPSHOT 1U                    // from here on the first attempt is over and the chip is idle

static ITEM        mItems[MAX_ITEMS];
static U32         mItemCount;
static U32         mChip[CFG_SNAPSHOT_SIZE / 4];
static int         mChipKnown;
static int         mPowered;
static int         mHostKnown;
static int         mSeenOff;
static U64         mStartUs;
static U64         mChipOnUs;                     // 0: not yet
static U64         mLastPollUs;
static U32         mNextSnapshot;
static U32         mCommand;
static PEEK_MEMORY mMemory;
static int         mMemoryKnown;
static U32         mMemoryLines;

static void LogTime(U64 NowUs, const char *What)
{
    U64 Us = NowUs - mStartUs;

    PeekLog("+%u.%03u ms %s\n", (U32)(Us / 1000), (U32)(Us % 1000), What);
}

static void AddItem(PEEK_REGION Region, U32 Offset)
{
    ITEM *Item;

    if (mItemCount == MAX_ITEMS) {
        PeekLog("item table is full, %s %x left out\n", mRegionNames[Region], Offset);
        return;
    }
    Item = &mItems[mItemCount++];
    Item->Region = Region;
    Item->Offset = Offset;
    Item->Value = PeekRead(Region, Offset);
    Item->Changes = 0;
    PeekLog("%s %05x = %08x\n", mRegionNames[Region], Offset, Item->Value);
}

static void AddItems(PEEK_REGION Region, const U32 *Offsets, U32 Count)
{
    U32 I;

    for (I = 0; I < Count; I++) {
        AddItem(Region, Offsets[I]);
    }
}

static void SampleItems(U64 NowUs, int GccOnly)
{
    U32 I;
    U32 Value;
    U64 Us = NowUs - mStartUs;

    for (I = 0; I < mItemCount; I++) {
        ITEM *Item = &mItems[I];

        if ((Item->Region == RegionGcc) != GccOnly) {
            continue;
        }
        Value = PeekRead(Item->Region, Item->Offset);
        if (Value == Item->Value) {
            continue;
        }
        if (Item->Changes < MAX_CHANGES) {
            PeekLog("+%u.%03u ms %s %05x %08x -> %08x\n", (U32)(Us / 1000), (U32)(Us % 1000),
                    mRegionNames[Item->Region], Item->Offset, Item->Value, Value);
        }
        Item->Value = Value;
        Item->Changes++;
    }
}

// Reads GCC only, so it is always safe.
static int ControllerHasPower(void)
{
    U32 I;

    if ((PeekRead(RegionGcc, GCC_PCIE0_GDSCR) & GDSC_POWERED) == 0) {
        return 0;
    }
    for (I = 0; I < COUNT(mNeededClocks); I++) {
        // A clock with hardware gating may read as off while it is only idle.
        if ((PeekRead(RegionGcc, mNeededClocks[I]) & (CBCR_OFF | CBCR_HW_GATED)) == CBCR_OFF) {
            return 0;
        }
    }
    return 1;
}

static U32 FindWifiEntry(void)
{
    U32 I;
    U32 Smr;
    U32 Found = NO_ENTRY;
    U32 Groups = PeekRead(RegionSmmu, SMMU_ID0) & 0xFFU;

    for (I = 0; I < Groups; I++) {
        Smr = PeekRead(RegionSmmu, SMMU_SMR(I));
        if ((Smr & SMR_VALID) == 0) {
            continue;
        }
        PeekLog("smmu entry %u: smr %08x s2cr %08x\n", I, Smr, PeekRead(RegionSmmu, SMMU_S2CR(I)));
        if (((Smr ^ STREAM_WIFI) & SMR_ID_MASK & ~(Smr >> 16)) == 0) {
            Found = I;
        }
    }
    return Found;
}

static void AddSmmuItems(void)
{
    U32 Entry;
    U32 S2cr;
    U32 Id1;
    U32 Shift;
    U32 Bank;

    AddItems(RegionSmmu, mSmmuOffsets, COUNT(mSmmuOffsets));
    Entry = FindWifiEntry();
    if (Entry == NO_ENTRY) {
        PeekLog("smmu: NO entry for the Wi-Fi chip\n");
        return;
    }
    AddItem(RegionSmmu, SMMU_SMR(Entry));
    AddItem(RegionSmmu, SMMU_S2CR(Entry));
    S2cr = PeekRead(RegionSmmu, SMMU_S2CR(Entry));
    if (S2CR_TYPE(S2cr) != 0) {
        return;                                   // no context bank involved
    }
    Id1 = PeekRead(RegionSmmu, SMMU_ID1);
    Shift = ((Id1 & 0x80000000U) != 0) ? 16 : 12;
    Bank = ((1U << (((Id1 >> 28) & 7U) + 1)) + (S2cr & 0xFFU)) << Shift;
    AddItem(RegionSmmu, Bank);                    // SCTLR
    AddItem(RegionSmmu, Bank + CB_FSR);
    AddItem(RegionSmmu, Bank + CB_FAR);
    AddItem(RegionSmmu, Bank + CB_FSYNR0);
}

// First look at everything on the phone's side of the link.  Flushed step by step: if one of them freezes the
// phone, the log shows which.
static void AddHostItems(void)
{
    U32 Offset;

    PeekLog("reading parf\n");
    PeekFlush();
    AddItems(RegionParf, mParfOffsets, COUNT(mParfOffsets));
    PeekLog("reading root port\n");
    PeekFlush();
    for (Offset = 0; Offset < 0x200; Offset += 4) {
        AddItem(RegionRootPort, Offset);
    }
    AddItems(RegionRootPort, mRootPortExtra, COUNT(mRootPortExtra));
    PeekLog("reading smmu\n");
    PeekFlush();
    AddSmmuItems();
    PeekLog("host side done\n");
    PeekFlush();
}

static void SampleMemory(U64 NowUs)
{
    PEEK_MEMORY Now;
    U64         Us = NowUs - mStartUs;

    if (!PeekCompareMemory(&Now)) {
        return;
    }
    if (mMemoryKnown && (Now.Different == mMemory.Different) && (Now.FirstOffset == mMemory.FirstOffset) &&
        (Now.LastOffset == mMemory.LastOffset)) {
        return;
    }
    mMemory = Now;
    mMemoryKnown = 1;
    if (mMemoryLines++ >= MAX_MEMORY_LINES) {
        return;
    }
    if (Now.Different == 0) {
        LogTime(NowUs, "memory: image is complete and correct");
        return;
    }
    PeekLog("+%u.%03u ms memory: %u words differ, first %05x (%08x, file %08x), last %05x\n", (U32)(Us / 1000),
            (U32)(Us % 1000), Now.Different, Now.FirstOffset, Now.FirstFound, Now.FirstExpected, Now.LastOffset);
}

static int LinkIsUp(void)
{
    U32 Status = PeekRead(RegionRootPort, CFG_LINK_STATUS);

    return (Status != NO_ANSWER) && ((Status & LINK_ACTIVE) != 0);
}

static void SnapshotChip(U64 NowUs)
{
    U32 Offset;
    U32 Value;

    LogTime(NowUs, "chip configuration space:");
    if (PeekRead(RegionChip, CFG_ID) == NO_ANSWER) {
        PeekLog("chip does not answer\n");
        return;
    }
    for (Offset = 0; Offset < CFG_SNAPSHOT_SIZE; Offset += 4) {
        Value = PeekRead(RegionChip, Offset);
        if (!mChipKnown) {
            if (Value != 0) {
                PeekLog("chip %03x = %08x\n", Offset, Value);
            }
        } else if (Value != mChip[Offset / 4]) {
            PeekLog("chip %03x %08x -> %08x\n", Offset, mChip[Offset / 4], Value);
        }
        mChip[Offset / 4] = Value;
    }
    mChipKnown = 1;
}

// What the Windows driver told the chip.  Only while the chip is on and idle.
static void SnapshotBar(void)
{
    U32 Offset;
    U32 Value;
    U32 Bar = PeekRead(RegionChip, CFG_BAR0) & ~0xFU;

    if ((PeekRead(RegionChip, CFG_COMMAND) & COMMAND_MEMORY) == 0 || (PeekRead(RegionChip, CFG_POWER) & 3U) != 0 ||
        PeekRead(RegionChip, CFG_BAR1) != 0 || (Bar & (BAR_ALIGNMENT - 1)) != 0 || Bar < PCIE_MEMORY_START ||
        Bar > PCIE_MEMORY_LAST) {
        PeekLog("chip registers are not reachable, bar %08x\n", Bar);
        return;
    }
    PeekLog("chip registers at %08x\n", Bar);
    PeekFlush();
    if (!PeekMapBar(Bar)) {
        PeekLog("cannot map them\n");
        return;
    }
    for (Offset = 0; Offset < BAR_DUMP_SIZE; Offset += 4) {
        Value = PeekRead(RegionBar, Offset);
        if (Value != 0) {
            PeekLog("bar %03x = %08x\n", Offset, Value);
        }
    }
    PeekLog("chip registers done\n");
    PeekFlush();
}

// Wait for Windows to switch the chip on, then take the snapshots at safe moments.
static void SampleChip(U64 NowUs)
{
    U32 Command;

    if (!LinkIsUp()) {
        return;
    }
    if (mChipOnUs != 0) {
        if ((mNextSnapshot < COUNT(mSnapshotUs)) && (NowUs - mChipOnUs >= mSnapshotUs[mNextSnapshot])) {
            // Too late (this thread was held up): skip it rather than hit a reset.
            if (NowUs - mChipOnUs < mSnapshotUs[mNextSnapshot] + 200000) {
                SnapshotChip(NowUs);
                if (mNextSnapshot >= FIRST_IDLE_SNAPSHOT) {
                    SnapshotBar();
                }
            } else {
                LogTime(NowUs, "chip snapshot skipped");
            }
            mNextSnapshot++;
        }
        return;
    }
    if (NowUs - mLastPollUs < CHIP_POLL_US) {
        return;
    }
    mLastPollUs = NowUs;
    Command = PeekRead(RegionChip, CFG_COMMAND);
    if (Command != mCommand) {
        PeekLog("chip command/status %08x -> %08x\n", mCommand, Command);
        mCommand = Command;
    }
    if (Command == NO_ANSWER) {
        return;
    }
    if ((Command & COMMAND_MEMORY) == 0) {
        mSeenOff = 1;
    } else if (mSeenOff) {
        mChipOnUs = NowUs;
        LogTime(NowUs, "Windows switched the chip on");
    }
}

void PeekStart(U64 NowUs)
{
    mItemCount = 0;
    mChipKnown = mPowered = mHostKnown = mSeenOff = mMemoryKnown = 0;
    mStartUs = NowUs;
    mChipOnUs = mLastPollUs = 0;
    mNextSnapshot = mMemoryLines = 0;
    mCommand = NO_ANSWER;

    PeekLog("reading gcc\n");
    PeekFlush();
    AddItems(RegionGcc, mGccOffsets, COUNT(mGccOffsets));
    PeekFlush();
}

int PeekTick(U64 NowUs)
{
    int Powered;

    if ((mChipOnUs == 0) ? (NowUs - mStartUs > PEEK_IDLE_US) : (NowUs - mChipOnUs > PEEK_WATCH_US)) {
        LogTime(NowUs, (mChipOnUs == 0) ? "Windows did not restart the chip" : "finished");
        return 0;
    }

    SampleItems(NowUs, 1);
    Powered = ControllerHasPower();
    if (Powered != mPowered) {
        LogTime(NowUs, Powered ? "PCIe controller has power and clocks" : "PCIe controller LOST power or clocks");
        mPowered = Powered;
    }
    SampleMemory(NowUs);
    if (!Powered) {
        return 1;
    }
    if (!mHostKnown) {
        AddHostItems();
        mHostKnown = 1;
        return 1;
    }
    SampleItems(NowUs, 0);
    SampleChip(NowUs);
    return 1;
}
