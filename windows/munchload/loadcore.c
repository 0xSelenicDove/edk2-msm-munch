/*
 * munchload core.
 *
 * Needs the Wi-Fi device to be disabled in Windows.  Before the first write it checks that the PCIe controller has
 * power, the link is up, the port is set up as Windows leaves it, nobody else uses the chip, and the SMMU lets the
 * chip reach memory.  If anything is different it stops: a wrong access can freeze the phone.
 *
 * It logs the supplies, clocks and pins as the firmware self-test does.  If a supply of the chip is lower than the
 * firmware asked for, it asks for the same again and repeats the download once.
 *
 * If the downloads fail, and the firmware has shown in this boot that it works, it switches the chip off and on and
 * tries again: first with the chip's configuration space as
 * the chip starts with it, then with what Windows had set there.
 *
 * The register sequence is the one that loads in the firmware self-test (MunchPcieSelfTest.c, test 1).
 */
#include "loadcore.h"
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchPowerDump.h"
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchChipCycle.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define NO_ANSWER           0xFFFFFFFFU

// GCC (offsets from 0x00100000)
#define GCC_PCIE0_GDSCR     0x6B004U
#define GDSC_POWERED        0x80000000U
#define CBCR_OFF            0x80000000U
#define CBCR_HW_GATED       0x00000002U

// PCI configuration space
#define CFG_ID              0x00U
#define CFG_COMMAND         0x04U
#define COMMAND_MASK        0xFFFFU               // the upper half is status, cleared by writing 1
#define COMMAND_MEMORY      0x2U
#define COMMAND_BUS_MASTER  0x4U
#define COMMAND_INTX_OFF    0x400U
#define CFG_BAR0            0x10U
#define CFG_BAR1            0x14U
#define CFG_BUSES           0x18U
#define CFG_MEMORY_WINDOW   0x20U
#define CFG_POWER           0x44U
#define POWER_MASK          0x7FFFU               // without the PME status, cleared by writing 1
#define POWER_STATE         0x3U
#define CFG_DEVICE_STATUS   0x78U
#define CFG_LINK_STATUS     0x80U
#define LINK_ACTIVE         0x20000000U
#define CFG_AER             0x100U
#define AER_ID              0x0001U
#define CONFIG_SIZE         0x1000U
#define ROOT_PORT_ID        0x010B17CBU
#define CHIP_ID             0x110117CBU
#define WINDOWS_BUSES       0x00010100U
#define WINDOWS_WINDOW      0x63F06030U           // 0x60300000 to 0x63FFFFFF
#define CHIP_BAR            0x63F00000U           // where Windows puts the chip's registers
#define BAR_FLAGS           0xFU

// SMMU
#define SMMU_GFSR           0x048U
#define SMMU_ID0            0x020U
#define SMMU_ID1            0x024U
#define SMMU_SMR(n)         (0x800U + (n) * 4U)
#define SMMU_S2CR(n)        (0xC00U + (n) * 4U)
#define SMR_VALID           0x80000000U
#define SMR_ID_MASK         0x7FFFU
#define S2CR_TYPE(v)        (((v) >> 16) & 3U)
#define SCTLR_TRANSLATE     0x1U
#define NO_BANK             0U
#define CB_FSR              0x58U
#define CB_FAR              0x60U
#define CB_FSYNR0           0x68U

// Chip registers.  Offsets from 0x80000 up go through a 512 KB window.
#define CHIP_WINDOW_SELECT  0x310CU
#define CHIP_WINDOW_ENABLE  0x40000000U
#define CHIP_WINDOW_START   0x80000U
#define CHIP_WINDOW_MASK    0x7FFFFU
#define CHIP_GLOBAL_RESET   0x3008U
#define CHIP_PRE_ARES_TIMER 0x01E40270U
#define CHIP_PRE_ARES_MHI   0x80000000U
#define CHIP_HOT_RST        0x01E402BCU
#define CHIP_HOT_RST_VAL    0x10U
#define CHIP_INT_ALL_CLEAR  0x01E08228U
#define CHIP_QFPROM_PWR     0x01F8031CU
#define CHIP_VDD4BLOW       0x4U
#define CHIP_COOKIE         0x01F80500U
#define CHIP_WARM_SW_ENTRY  0x01F80504U
#define CHIP_DEBUG_2        0x01F80508U
#define CHIP_RESET_CAUSE    0x01F8060CU
#define MHI_BHIOFF          0x28U
#define MHI_CTRL            0x38U
#define MHI_CTRL_RESET      0x2U
#define MHI_STATUS          0x48U

// Boot ROM download interface, offsets from MHI_BHIOFF
#define BHI_IMGADDR_LOW     0x08U
#define BHI_IMGADDR_HIGH    0x0CU
#define BHI_IMGSIZE         0x10U
#define BHI_IMGTXDB         0x18U
#define BHI_EXECENV         0x28U
#define BHI_STATUS          0x2CU
#define BHI_ERRCODE         0x30U
#define BHI_ERRDBG1         0x34U
#define BHI_ERRDBG2         0x38U
#define BHI_ERRDBG3         0x3CU
#define BHI_DUMP_SIZE       0x40U
#define BHI_STATUS_SHIFT    30
#define BHI_DONE            2U
#define BHIE_CLEAR_START    0x184U
#define BHIE_CLEAR_COUNT    7U
#define EXECENV_BOOT_ROM    0U

#define IMAGE_SIZE          0x40000U              // what the Windows driver announces
#define LOAD_TIMEOUT_US     1000000ULL
#define BOOT_ROM_TIMEOUT_MS 500U
#define START_TIMEOUT_MS    1000U
#define POLL_US             1000U

typedef struct {
    const char *Name;
    LOAD_BUFFER Buffer;
    int         Busy;                             // wait for the chip as the Qualcomm driver does, without sleeping
} TEST;

typedef struct {
    U32 PortCommand;
    U32 PortPower;
    U32 ChipCommand;
    U32 ChipPower;
    U32 ChipBar0;
    U32 ChipBar1;
} SAVED;

static const TEST mTests[] = {
    { "uncached buffer", BufferUncached, 1 },
    { "cached buffer", BufferCached, 1 },
    { "uncached buffer, sleeping while it loads", BufferUncached, 0 },
};
static const TEST mRestoredTest = { "after restoring the supply", BufferUncached, 1 };
static const TEST mCycledTest = { "after switching the chip off and on, old memory fault cleared", BufferUncached, 1 };
static const TEST mWindowsConfigTest = { "and with the settings Windows made", BufferUncached, 1 };

typedef struct {
    U32 Offset;
    U32 Mask;                                     // without status bits, cleared by writing 1
} CONFIG_REGISTER;

// Settings an operating system makes in the chip's configuration space.  The one that enables messages comes last.
static const CONFIG_REGISTER mChipSettings[] = {
    { 0x00C, 0x0000FFFF }, { 0x03C, 0x000000FF }, { 0x078, 0x0000FFFF }, { 0x080, 0x0000FFFF }, { 0x098, 0x0000FFFF },
    { 0x0A0, 0x0000FFFF }, { 0x108, 0xFFFFFFFF }, { 0x10C, 0xFFFFFFFF }, { 0x114, 0xFFFFFFFF }, { 0x1E8, 0xFFFFFFFF },
    { 0x1F8, 0xFFFFFFFF }, { 0x1F4, 0xFFFFFFFF }, { 0x054, 0xFFFFFFFF }, { 0x058, 0xFFFFFFFF }, { 0x05C, 0xFFFFFFFF },
    { 0x050, 0xFFFFFFFF },
};

// Without these the controller does not answer: slv_q2a, slv_axi, mstr_axi, cfg_ahb
static const U32 mNeededClocks[] = { 0x6B010, 0x6B014, 0x6B01C, 0x6B024 };
static const U32 mStreams[] = { 0x1C00, 0x1C01 };

// Registers the Windows driver sets to 0 before it resets the chip, in its order
static const U32 mClears[] = {
    0x58, 0x60, 0x68, 0x70, 0x74, 0x10, 0x5C, 0x58, 0x64, 0x60,
    0x6C, 0x68, 0x84, 0x9C, 0x80, 0x98, 0x8C, 0xA4, 0x88, 0xA0
};
static const U32 mClearsLast[] = { 0x360, 0x368, 0x394, 0x39C };

static U32 mConfig[CONFIG_SIZE / 4];              // the chip's configuration space before it was switched off
static U32 mTestNumber;
static U32 mBhi;
static U32 mBank;                                 // SMMU context bank of the chip
static int mLost;                                 // the link went down: no access to the chip any more

static int LinkIsUp(void)
{
    U32 Status = LoadRead(RegionRootPort, CFG_LINK_STATUS);

    return (Status != NO_ANSWER) && ((Status & LINK_ACTIVE) != 0);
}

// Every access to the chip's registers goes through here.  The link status is read on the phone's side.
static int ChipReachable(void)
{
    if (!mLost && !LinkIsUp()) {
        mLost = 1;
        LoadLog("    LINK DOWN: no further access to the chip\n");
        LoadFlush();
    }
    return !mLost;
}

static U32 ChipWindow(U32 Offset)
{
    if (Offset < CHIP_WINDOW_START) {
        return Offset;
    }
    LoadWrite(RegionBar, CHIP_WINDOW_SELECT, CHIP_WINDOW_ENABLE | ((Offset >> 19) & 0x3FU));
    (void)LoadRead(RegionBar, CHIP_WINDOW_SELECT);
    return CHIP_WINDOW_START + (Offset & CHIP_WINDOW_MASK);
}

static U32 ChipRead(U32 Offset)
{
    return ChipReachable() ? LoadRead(RegionBar, ChipWindow(Offset)) : NO_ANSWER;
}

static void ChipWrite(U32 Offset, U32 Value)
{
    if (ChipReachable()) {
        LoadWrite(RegionBar, ChipWindow(Offset), Value);
    }
}

static void ChipSetBits(U32 Offset, U32 Clear, U32 Set)
{
    U32 Value = ChipRead(Offset);

    if (Value != NO_ANSWER) {
        ChipWrite(Offset, (Value & ~Clear) | Set);
    }
}

// Reads GCC only, so it is always safe.
static int ControllerHasPower(void)
{
    U32 I;

    if ((LoadRead(RegionGcc, GCC_PCIE0_GDSCR) & GDSC_POWERED) == 0) {
        return 0;
    }
    for (I = 0; I < COUNT(mNeededClocks); I++) {
        // A clock with hardware gating may read as off while it is only idle.
        if ((LoadRead(RegionGcc, mNeededClocks[I]) & (CBCR_OFF | CBCR_HW_GATED)) == CBCR_OFF) {
            return 0;
        }
    }
    return 1;
}

// Offset of the context bank the SMMU uses for a stream, or NO_BANK.
static U32 FindBank(U32 Stream)
{
    U32 I;
    U32 Smr;
    U32 S2cr;
    U32 Id1;
    U32 Shift;
    U32 Groups = LoadRead(RegionSmmu, SMMU_ID0) & 0xFFU;

    for (I = 0; I < Groups; I++) {
        Smr = LoadRead(RegionSmmu, SMMU_SMR(I));
        if ((Smr & SMR_VALID) == 0 || ((Smr ^ Stream) & SMR_ID_MASK & ~(Smr >> 16)) != 0) {
            continue;
        }
        S2cr = LoadRead(RegionSmmu, SMMU_S2CR(I));
        LoadLog("smmu stream %x: entry %u smr %08x s2cr %08x\n", Stream, I, Smr, S2cr);
        if (S2CR_TYPE(S2cr) != 0) {
            return NO_BANK;
        }
        Id1 = LoadRead(RegionSmmu, SMMU_ID1);
        Shift = ((Id1 & 0x80000000U) != 0) ? 16 : 12;
        return ((1U << (((Id1 >> 28) & 7U) + 1)) + (S2cr & 0xFFU)) << Shift;
    }
    return NO_BANK;
}

// The firmware gave both streams of the chip a context bank without translation.  Anything else blocks its access.
static int SmmuIsReady(void)
{
    U32 I;
    U32 Control;

    for (I = 0; I < COUNT(mStreams); I++) {
        mBank = FindBank(mStreams[I]);
        if (mBank == NO_BANK) {
            LoadLog("smmu: no usable entry for stream %x\n", mStreams[I]);
            return 0;
        }
        Control = LoadRead(RegionSmmu, mBank);
        LoadLog("smmu bank at %x: sctlr %08x\n", mBank, Control);
        if ((Control & SCTLR_TRANSLATE) != 0) {
            LoadLog("smmu: translation is on\n");
            return 0;
        }
    }
    return 1;
}

static int PortIsReady(void)
{
    U32 Id = LoadRead(RegionRootPort, CFG_ID);
    U32 Buses = LoadRead(RegionRootPort, CFG_BUSES);
    U32 Window = LoadRead(RegionRootPort, CFG_MEMORY_WINDOW);

    LoadLog("root port %08x command %08x buses %08x window %08x power %08x link %08x\n", Id,
            LoadRead(RegionRootPort, CFG_COMMAND), Buses, Window, LoadRead(RegionRootPort, CFG_POWER),
            LoadRead(RegionRootPort, CFG_LINK_STATUS));
    LoadFlush();
    return Id == ROOT_PORT_ID && Buses == WINDOWS_BUSES && Window == WINDOWS_WINDOW && LinkIsUp();
}

static int ChipIsFree(void)
{
    U32 Id = LoadRead(RegionChip, CFG_ID);
    U32 Command = LoadRead(RegionChip, CFG_COMMAND);

    LoadLog("chip %08x command %08x bar %08x %08x power %08x\n", Id, Command, LoadRead(RegionChip, CFG_BAR0),
            LoadRead(RegionChip, CFG_BAR1), LoadRead(RegionChip, CFG_POWER));
    LoadFlush();
    return Id == CHIP_ID && (Command & (COMMAND_MEMORY | COMMAND_BUS_MASTER)) == 0;
}

static int Ready(void)
{
    if (!ControllerHasPower()) {
        LoadLog("stop: the PCIe controller has no power or clocks\n");
        return 0;
    }
    if (!PortIsReady()) {
        LoadLog("stop: the root port is not set up as expected\n");
        return 0;
    }
    if (!SmmuIsReady()) {
        LoadLog("stop: the chip cannot reach memory\n");
        return 0;
    }
    if (!ChipIsFree()) {
        LoadLog("stop: the chip is missing or in use, disable the Wi-Fi device first\n");
        return 0;
    }
    return 1;
}

static void SetPower(LOAD_REGION Region, U32 Power)
{
    LoadWrite(Region, CFG_POWER, Power & POWER_MASK);
    LoadSleepMs(20);                              // the specification asks for 10 ms
}

static int PlaceRegisters(void)
{
    LoadWrite(RegionChip, CFG_BAR0, CHIP_BAR);
    LoadWrite(RegionChip, CFG_BAR1, 0);
    return (LoadRead(RegionChip, CFG_BAR0) & ~BAR_FLAGS) == CHIP_BAR && LoadRead(RegionChip, CFG_BAR1) == 0 &&
           (LoadRead(RegionChip, CFG_POWER) & POWER_STATE) == 0;
}

static void EnableChip(void)
{
    LoadWrite(RegionChip, CFG_COMMAND, COMMAND_INTX_OFF | COMMAND_MEMORY | COMMAND_BUS_MASTER);
    LoadLog("chip is on: command %08x, root port %08x\n", LoadRead(RegionChip, CFG_COMMAND),
            LoadRead(RegionRootPort, CFG_COMMAND));
    LoadFlush();
}

static int SwitchOn(SAVED *Saved)
{
    Saved->PortCommand = LoadRead(RegionRootPort, CFG_COMMAND) & COMMAND_MASK;
    Saved->PortPower = LoadRead(RegionRootPort, CFG_POWER);
    Saved->ChipCommand = LoadRead(RegionChip, CFG_COMMAND) & COMMAND_MASK;
    Saved->ChipPower = LoadRead(RegionChip, CFG_POWER);
    Saved->ChipBar0 = LoadRead(RegionChip, CFG_BAR0);
    Saved->ChipBar1 = LoadRead(RegionChip, CFG_BAR1);

    if ((Saved->PortPower & POWER_STATE) != 0) {
        SetPower(RegionRootPort, Saved->PortPower & ~POWER_STATE);
    }
    LoadWrite(RegionRootPort, CFG_COMMAND, Saved->PortCommand | COMMAND_MEMORY | COMMAND_BUS_MASTER);
    if ((Saved->ChipPower & POWER_STATE) != 0) {
        SetPower(RegionChip, Saved->ChipPower & ~POWER_STATE);
    }
    if (!PlaceRegisters() || !LoadMapBar(CHIP_BAR)) {
        LoadLog("stop: the chip's registers cannot be reached, bar %08x\n", LoadRead(RegionChip, CFG_BAR0));
        return 0;
    }
    EnableChip();
    return 1;
}

// Returns 1 if the chip certainly no longer uses memory.
static int SwitchOff(const SAVED *Saved)
{
    U32 Command;

    if (mLost || !LinkIsUp()) {
        LoadLog("the link is down, nothing restored\n");
        return 0;
    }
    LoadWrite(RegionChip, CFG_COMMAND, Saved->ChipCommand);
    Command = LoadRead(RegionChip, CFG_COMMAND);  // all ones, no answer, counts as not quiet
    LoadWrite(RegionChip, CFG_BAR0, Saved->ChipBar0 & ~BAR_FLAGS);
    LoadWrite(RegionChip, CFG_BAR1, Saved->ChipBar1);
    if ((Saved->ChipPower & POWER_STATE) != 0) {
        SetPower(RegionChip, Saved->ChipPower);
    }
    LoadWrite(RegionRootPort, CFG_COMMAND, Saved->PortCommand);
    if ((Saved->PortPower & POWER_STATE) != 0) {
        SetPower(RegionRootPort, Saved->PortPower);
    }
    LoadLog("chip is off again: command %08x, root port %08x\n", LoadRead(RegionChip, CFG_COMMAND),
            LoadRead(RegionRootPort, CFG_COMMAND));
    return (Command & COMMAND_BUS_MASTER) == 0;
}

// Bring the chip back to its boot ROM.  0 if it does not get there.
static int ChipReset(void)
{
    U32 Ms;
    U32 Env = NO_ANSWER;

    ChipSetBits(CHIP_HOT_RST, 0, CHIP_HOT_RST_VAL);
    LoadSleepMs(5);
    ChipWrite(CHIP_INT_ALL_CLEAR, 0xFFFFFFFFU);
    ChipSetBits(CHIP_QFPROM_PWR, CHIP_VDD4BLOW, 0);
    ChipWrite(CHIP_WARM_SW_ENTRY, 0);
    LoadSleepMs(10);
    (void)ChipRead(CHIP_RESET_CAUSE);             // cleared by reading

    ChipSetBits(CHIP_GLOBAL_RESET, 0, 1);
    (void)ChipRead(CHIP_GLOBAL_RESET);
    LoadSleepMs(10);
    ChipSetBits(CHIP_GLOBAL_RESET, 1, 0);
    (void)ChipRead(CHIP_GLOBAL_RESET);
    LoadSleepMs(10);
    ChipWrite(MHI_CTRL, MHI_CTRL_RESET);
    LoadSleepMs(50);

    mBhi = ChipRead(MHI_BHIOFF);
    if (mBhi == 0 || mBhi >= CHIP_WINDOW_START || (mBhi & 3U) != 0) {
        LoadLog("    reset: bad bhi offset %08x\n", mBhi);
        mBhi = 0;
        return 0;
    }
    for (Ms = 0; Ms < BOOT_ROM_TIMEOUT_MS && !mLost; Ms++) {
        Env = ChipRead(mBhi + BHI_EXECENV);
        if (Env == EXECENV_BOOT_ROM) {
            return 1;
        }
        LoadSleepMs(1);
    }
    LoadLog("    reset: no boot rom, env %08x mhi status %08x\n", Env, ChipRead(MHI_STATUS));
    return 0;
}

static void ClearDebug(void)
{
    (void)ChipRead(CHIP_COOKIE);
    (void)ChipRead(CHIP_WARM_SW_ENTRY);
    ChipWrite(CHIP_WARM_SW_ENTRY, 0);
    LoadSleepMs(10);
    (void)ChipRead(CHIP_WARM_SW_ENTRY);
    ChipWrite(CHIP_DEBUG_2, 0);
    (void)ChipRead(CHIP_RESET_CAUSE);
}

// What the Windows driver does right before a download.
static void ResetLikeDriver(void)
{
    U32 I;

    ChipSetBits(CHIP_PRE_ARES_TIMER, 0, CHIP_PRE_ARES_MHI);
    for (I = 0; I < BHIE_CLEAR_COUNT; I++) {
        ChipWrite(mBhi + BHIE_CLEAR_START + I * 4, 0);
    }
    for (I = 0; I < COUNT(mClears); I++) {
        ChipWrite(mClears[I], 0);
    }
    ClearDebug();
    for (I = 0; I < COUNT(mClearsLast); I++) {
        ChipWrite(mClearsLast[I], 0);
    }
    ChipSetBits(CHIP_GLOBAL_RESET, 0, 1);
    LoadSleepMs(50);
    ChipSetBits(CHIP_GLOBAL_RESET, 1, 0);
    LoadSleepMs(20);
    (void)ChipRead(CHIP_GLOBAL_RESET);
    (void)ChipRead(MHI_STATUS);
    ChipWrite(MHI_CTRL, MHI_CTRL_RESET);
    LoadSleepMs(10);
    ClearDebug();
    (void)ChipRead(mBhi + BHI_EXECENV);
}

static void LogErrors(const char *When)
{
    U32 PortAer = (LoadRead(RegionRootPort, CFG_AER) & 0xFFFFU) == AER_ID;
    U32 ChipAer = (LoadRead(RegionChip, CFG_AER) & 0xFFFFU) == AER_ID;

    LoadLog("    %s: smmu gfsr %08x fsr %08x far %08x synr %08x\n", When, LoadRead(RegionSmmu, SMMU_GFSR),
            LoadRead(RegionSmmu, mBank + CB_FSR), LoadRead(RegionSmmu, mBank + CB_FAR),
            LoadRead(RegionSmmu, mBank + CB_FSYNR0));
    LoadLog("    %s: port devsta %08x aer %08x %08x link %08x, chip devsta %08x aer %08x %08x\n", When,
            LoadRead(RegionRootPort, CFG_DEVICE_STATUS), PortAer ? LoadRead(RegionRootPort, CFG_AER + 0x04) : 0,
            PortAer ? LoadRead(RegionRootPort, CFG_AER + 0x10) : 0, LoadRead(RegionRootPort, CFG_LINK_STATUS),
            LoadRead(RegionChip, CFG_DEVICE_STATUS), ChipAer ? LoadRead(RegionChip, CFG_AER + 0x04) : 0,
            ChipAer ? LoadRead(RegionChip, CFG_AER + 0x10) : 0);
}

// Ring the doorbell and wait for the boot ROM's verdict.  Same register order as the Windows driver.
static U32 Download(U64 Address, U32 Session, int Busy, U32 *Ms)
{
    U64 Start;
    U32 Status = 0;

    ChipWrite(mBhi + BHI_STATUS, 0);
    ChipWrite(mBhi + BHI_IMGADDR_HIGH, (U32)(Address >> 32));
    ChipWrite(mBhi + BHI_IMGADDR_LOW, (U32)Address);
    ChipWrite(mBhi + BHI_IMGSIZE, IMAGE_SIZE);
    ChipWrite(mBhi + BHI_IMGTXDB, Session);

    Start = LoadNowUs();
    while (Status == 0 && !mLost && LoadNowUs() - Start < LOAD_TIMEOUT_US) {
        if (Busy) {
            LoadStallUs(POLL_US);
        } else {
            LoadSleepMs(POLL_US / 1000);
        }
        Status = ChipRead(mBhi + BHI_STATUS) >> BHI_STATUS_SHIFT;
    }
    *Ms = (U32)((LoadNowUs() - Start) / 1000);
    return Status;
}

static void LogStart(void)
{
    U32 Ms;
    U32 Env = EXECENV_BOOT_ROM;

    for (Ms = 0; Ms < START_TIMEOUT_MS && !mLost; Ms++) {
        Env = ChipRead(mBhi + BHI_EXECENV);
        if (Env != EXECENV_BOOT_ROM) {
            break;
        }
        LoadSleepMs(1);
    }
    LoadLog("    env %08x, mhi status %08x\n", Env, ChipRead(MHI_STATUS));
}

static const char *Verdict(U32 Status)
{
    if (mLost) {
        return "link lost";
    }
    if (Status == BHI_DONE) {
        return "LOADED";
    }
    return (Status == 0) ? "no answer" : "FAILED";
}

// Returns 1 if the firmware was loaded.
static int RunTest(const TEST *Test)
{
    U32 Number = ++mTestNumber;
    U64 Address;
    U32 Status;
    U32 Offset;
    U32 Ms;

    LoadLog("test %u: %s\n", Number, Test->Name);
    LoadFlush();
    if (!ChipReset()) {
        LoadLog("result %u: chip not ready\n", Number);
        return 0;
    }
    Address = LoadFillBuffer(Test->Buffer);
    if (Address == 0) {
        LoadLog("result %u: no buffer\n", Number);
        return 0;
    }
    LogErrors("before");
    ResetLikeDriver();
    LoadLog("    image at %08x%08x, doorbell next\n", (U32)(Address >> 32), (U32)Address);
    LoadFlush();
    Status = Download(Address, Number, Test->Busy, &Ms);
    LoadLog("result %u: %s after %u ms, status %08x err %08x dbg %08x %08x %08x\n", Number, Verdict(Status), Ms,
            ChipRead(mBhi + BHI_STATUS), ChipRead(mBhi + BHI_ERRCODE), ChipRead(mBhi + BHI_ERRDBG1),
            ChipRead(mBhi + BHI_ERRDBG2), ChipRead(mBhi + BHI_ERRDBG3));
    LoadFlush();
    if (mLost) {
        return 0;
    }
    LogErrors("after");
    LoadLog("    image in memory: %u words differ from the file\n", LoadCheckBuffer(Test->Buffer));
    for (Offset = 0; Offset < BHI_DUMP_SIZE; Offset += 4) {
        LoadLog("    bhi %02x = %08x\n", Offset, ChipRead(mBhi + Offset));
    }
    if (Status == BHI_DONE) {
        LogStart();
    }
    LoadFlush();
    return Status == BHI_DONE;
}

// Repeat the download if a supply of the chip was low and could be restored.
static void RunRestoredTest(void)
{
    U32 Low = PowerCountLowRails();
    U32 Restored;

    LoadLog("low supplies: %u\n", Low);
    LoadFlush();
    if (Low == 0) {
        return;
    }
    Restored = PowerRestoreLowRails();
    LoadLog("restored %u, still low: %u\n", Restored, PowerCountLowRails());
    PowerDump();
    LoadFlush();
    if (Restored != 0) {
        (void)RunTest(&mRestoredTest);
    }
}

static void LogConfigChanges(void)
{
    U32 Offset;
    U32 Now;

    for (Offset = 0; Offset < CONFIG_SIZE; Offset += 4) {
        Now = LoadRead(RegionChip, Offset);
        if (Now != mConfig[Offset / 4]) {
            LoadLog("    config %03x: Windows %08x, fresh %08x\n", Offset, mConfig[Offset / 4], Now);
        }
    }
    LoadFlush();
}

static void RestoreConfig(void)
{
    U32 I;

    for (I = 0; I < COUNT(mChipSettings); I++) {
        LoadWrite(RegionChip, mChipSettings[I].Offset, mConfig[mChipSettings[I].Offset / 4] & mChipSettings[I].Mask);
    }
}

// Is the chip itself in a bad state?  Then the download works after switching the chip off and on.
// With SCTLR.HUPCF = 0 and CFRE = 0 the SMMU may answer every read of the chip with zeros while an earlier fault is
// still recorded.  The firmware clears old faults before each download; in Windows nobody does.  Clearing it on a chip
// that had already failed did not help, so it is done here on a chip that was just switched on.
static void ClearOldFault(void)
{
    U32 Fault = LoadRead(RegionSmmu, mBank + CB_FSR);

    LoadLog("old memory fault: %08x at %08x\n", Fault, LoadRead(RegionSmmu, mBank + CB_FAR));
    LoadFlush();
    if (Fault == 0) {
        return;
    }
    LoadWrite(RegionSmmu, mBank + CB_FSR, Fault);  // write 1 to clear
    LoadLog("memory fault is now: %08x\n", LoadRead(RegionSmmu, mBank + CB_FSR));
    LoadFlush();
}

static void RunCycledTests(void)
{
    CHIP_CYCLE_RESULT Result;
    U32               Offset;
    int               Loaded;

    if (!LoadCycleAllowed()) {
        LoadLog("result: switching the chip off and on was skipped, test 5 of the firmware did not load\n");
        LoadFlush();
        return;
    }
    LoadLog("switching the chip off and on\n");
    LoadFlush();
    (void)ChipReset();
    if (mLost) {
        return;
    }
    LoadWrite(RegionChip, CFG_COMMAND, COMMAND_INTX_OFF);
    for (Offset = 0; Offset < CONFIG_SIZE; Offset += 4) {
        mConfig[Offset / 4] = LoadRead(RegionChip, Offset);
    }
    LoadFlush();
    Result = ChipPowerCycle();
    LoadLog("result of switching: %d (2 is good)\n", (int)Result);
    LoadFlush();
    if (Result == ChipCycleRefused) {
        EnableChip();
        return;
    }
    mLost = (Result != ChipCycleDone);
    if (mLost) {
        return;
    }
    LogConfigChanges();
    if (!PlaceRegisters()) {
        LoadLog("the chip's registers cannot be reached\n");
        mLost = 1;
        return;
    }
    ClearOldFault();
    EnableChip();
    Loaded = RunTest(&mCycledTest);
    if (mLost) {
        return;
    }
    RestoreConfig();
    if (Loaded) {
        (void)RunTest(&mWindowsConfigTest);
    } else {
        LoadLog("result 5: not run, it only follows a good result 4\n");
    }
}

int LoadRun(void)
{
    SAVED Saved;
    U32   I;
    int   Loaded = 0;
    int   Quiet;

    mBhi = mBank = 0;
    mLost = 0;
    mTestNumber = 0;
    if (!Ready()) {
        LoadFlush();
        return 1;
    }
    if (SwitchOn(&Saved)) {
        PowerDump();
        LoadFlush();
        for (I = 0; I < COUNT(mTests) && !mLost; I++) {
            Loaded += RunTest(&mTests[I]);
        }
        if (!mLost) {
            RunRestoredTest();
        }
        if (!mLost && Loaded == 0) {
            RunCycledTests();
        }
        LoadLog("resetting the chip\n");
        LoadFlush();
        (void)ChipReset();                        // stops the code that was loaded
    }
    Quiet = SwitchOff(&Saved);
    LoadLog("finished%s\n", Quiet ? "" : ", buffers kept");
    LoadFlush();
    return Quiet;
}
