/*
 * Simulated phone for loadcore.c: fails on every access that could freeze the real one.
 * cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -DLOAD_HOST_TEST -o t test_loadcore.c loadcore.c
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "loadcore.h"
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchPowerDump.h"
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchChipCycle.h"

#define CHECK(x) do { if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); mFailed = 1; } } while (0)
#define LOAD_US 339000U
#define BHI 0x100U
#define BANK 0xC9000U

enum { Loads, LikeWindows, NoAnswer };

static U32  mGcc[0x91000 / 4], mPort[0x400], mChip[0x400], mSmmu[0x100000 / 4], mLow[0x80000 / 4], mHigh[64][0x80000 / 4];
static U64  mNow, mDoorbell, mLoseLinkAt;
static int  mFailed, mMapped, mFilled[BufferCount], mOutcome, mDownloads, mRunning, mMapFails, mFillFails, mBarStuck;
static int  mStalled, mChipOnce, mCleared74, mPulses, mSessions[8], mUsed[8], mBusyWait[8];
static unsigned int mLowRails, mRestorable;            // supplies that are low, and how many of them can be restored
static int  mForbidden, mBadBhi, mCycles, mCycleResult, mCycleFixes, mWindowsBreaks;
static int  mFaultBlocks, mTired, mClears;            // as suspected: a recorded fault blocks, and a failed chip stays bad
static int  mDumps, mRestores, mFixes;
static char mLog[200000];
static size_t mLength, mFlushed;

void PowerDump(void) { mDumps++; LoadLog("power dump\n"); }
unsigned int PowerCountLowRails(void) { return mLowRails; }
unsigned int PowerRestoreLowRails(void)
{
    CHECK(mLowRails != 0 && mDownloads == 3);           // never without need
    mRestores++;
    mLowRails -= mRestorable;
    if (mFixes && mLowRails == 0) {
        mOutcome = Loads;
    }
    return mRestorable;
}

static int LinkUp(void);
int LoadCycleAllowed(void) { return !mForbidden; }
CHIP_CYCLE_RESULT ChipPowerCycle(void)
{
    CHECK(!mForbidden);
    CHECK((mChip[1] & 6) == 0 && !mRunning && mDoorbell == 0 && LinkUp() && mFlushed == mLength);
    mCycles++;
    if (mCycleResult == ChipCycleRefused) { return ChipCycleRefused; }
    if (mCycleResult == ChipCycleLost) {
        mChip[0] = 0xFFFFFFFFU;                   // the link may be up all the same
        return ChipCycleLost;
    }
    mChip[1] = 0x00100000U; mChip[4] = 4; mChip[0x44 / 4] = 8; mChip[0x78 / 4] = 0x00002810U; mChip[0x80 / 4] = 0x10120000U;
    memset(mLow, 0, sizeof(mLow)); mLow[0x28 / 4] = BHI; mLow[0x3008 / 4] = 4;
    if (mCycleFixes) { mOutcome = Loads; }
    mTired = 0;
    return ChipCycleDone;
}

static int LinkUp(void) { return (mPort[0x80 / 4] & 0x20000000U) != 0; }

static void Tick(U64 Us)
{
    mNow += Us;
    if (mLoseLinkAt != 0 && mNow >= mLoseLinkAt) {
        mPort[0x80 / 4] = 0x90120008U;
    }
    if (mDoorbell != 0 && mNow - mDoorbell >= LOAD_US) {
        mDoorbell = 0;
        if (mFaultBlocks && (mTired || mSmmu[(BANK + 0x58) / 4] != 0)) {
            mLow[(BHI + 0x2C) / 4] = 0xFFFFFFFFU;
            mLow[(BHI + 0x30) / 4] = mTired ? 0xEF110000U : 0xEF128100U;
            mTired = 1;
        } else if (mOutcome == Loads) {
            mLow[(BHI + 0x2C) / 4] = 0x80000000U | mLow[(BHI + 0x18) / 4];
            mLow[(BHI + 0x28) / 4] = 1;
            mRunning = 1;
        } else if (mOutcome == LikeWindows) {
            mLow[(BHI + 0x2C) / 4] = 0xFFFFFFFFU;
            mLow[(BHI + 0x30) / 4] = 0xEF110000U;
        }
    }
}

void LoadSleepMs(U32 Ms) { CHECK(Ms > 0); Tick(Ms * 1000ULL + 300); }
void LoadStallUs(U32 Us) { mStalled = 1; Tick(Us); }
U64  LoadNowUs(void) { return mNow; }

void LoadLog(const char *Format, ...)
{
    va_list Args;

    va_start(Args, Format);
    mLength += (size_t)vsnprintf(mLog + mLength, sizeof(mLog) - mLength, Format, Args);
    va_end(Args);
    CHECK(mLength < sizeof(mLog));
}

void LoadFlush(void) { mFlushed = mLength; }

static U32 *Register(LOAD_REGION Region, U32 Offset, int Write)
{
    static U32 Dead;
    U32        Powered = mGcc[0x6B004 / 4] >> 31;

    CHECK((Offset & 3) == 0);
    if (Region == RegionGcc) {
        CHECK(!Write);
        return &mGcc[Offset / 4];
    }
    CHECK(Powered && (mGcc[0x6B010 / 4] & 0x80000002U) != 0x80000000U);
    if (Region == RegionRootPort) {
        return &mPort[Offset / 4];
    }
    if (Region == RegionSmmu) {
        CHECK(!Write || (Offset == BANK + 0x58 && mCycles == 1 && mCycleResult == ChipCycleDone && (mChip[1] & 6) == 0));
        return &mSmmu[Offset / 4];
    }
    Dead = 0xFFFFFFFFU;
    if (Region == RegionChip) {
        CHECK(LinkUp());
        return (LinkUp() && (mPort[0x44 / 4] & 3) == 0) || !Write ? &mChip[Offset / 4] : &Dead;
    }
    CHECK(Region == RegionBar && mMapped);
    CHECK(LinkUp() && (mChip[1] & 2) != 0 && (mPort[1] & 2) != 0);
    CHECK((mChip[0x44 / 4] & 3) == 0 && (mPort[0x44 / 4] & 3) == 0 && (mChip[4] & ~0xFU) == 0x63F00000U);
    CHECK(Offset < 0x100000);
    if (Offset >= 0x80000) {
        CHECK((mLow[0x310C / 4] & 0x40000000U) != 0);
        return &mHigh[mLow[0x310C / 4] & 0x3F][(Offset - 0x80000) / 4];
    }
    return &mLow[Offset / 4];
}

U32 LoadRead(LOAD_REGION Region, U32 Offset) { return *Register(Region, Offset, 0); }

static void Doorbell(U32 Session)
{
    U32 Address = mLow[(BHI + 8) / 4];
    int Buffer = (Address == 0x90000000U) ? BufferUncached : BufferCached;

    CHECK(mDownloads < 7);
    mDownloads++;
    mSessions[mDownloads] = (int)Session;
    mUsed[mDownloads] = Buffer;
    CHECK(Address == 0x90000000U || Address == 0x90100000U);
    CHECK(mFilled[Buffer] && mLow[(BHI + 0xC) / 4] == 0 && mLow[(BHI + 0x10) / 4] == 0x40000);
    CHECK((mChip[1] & 0xFFFF) == 0x406 && (mPort[1] & 6) == 6);
    CHECK((mLow[0x3008 / 4] & 1) == 0 && (mBadBhi || mPulses == 2 * mDownloads + mCycles));   // two resets before each
    CHECK(mCleared74 && !mRunning && mLow[(BHI + 0x2C) / 4] == 0);
    CHECK(mFlushed == mLength);                    // the log is on disk before anything can go wrong
    mCleared74 = 0;
    mStalled = 0;
    mDoorbell = mNow;
}

void LoadWrite(LOAD_REGION Region, U32 Offset, U32 Value)
{
    U32 *Target = Register(Region, Offset, 1);
    U32  Old = *Target;

    if (Region == RegionSmmu) {
        CHECK(mFlushed == mLength);
        mClears++;
        *Target = Old & ~Value;
        return;
    }
    if (Region == RegionRootPort || Region == RegionChip) {
        if (Region == RegionChip && mCycles == 1 && mCycleResult == ChipCycleDone && Offset != 4 && Offset != 0x44 &&
            Offset != 0x10 && Offset != 0x14) {   // Windows' settings, written back
            CHECK((Offset != 0x78 && Offset != 0x80 && Offset != 0x98) || (Value >> 16) == 0);
            CHECK(Offset != 0 && Offset != 8 && Offset < 0x200);
            if (Offset == 0x80 && mWindowsBreaks) { mOutcome = LikeWindows; }
            *Target = (Offset == 0x78 || Offset == 0x80) ? (Value | (Old & 0xFFFF0000U)) : Value;
            return;
        }
        CHECK(Offset == 4 || Offset == 0x44 || (Region == RegionChip && (Offset == 0x10 || Offset == 0x14)));
        CHECK(Offset != 4 || (Value >> 16) == 0);  // status bits are cleared by writing 1
        CHECK(Offset != 0x44 || (Value & 0x8000) == 0);
        if (Region == RegionChip && Offset == 4 && (Value & 4) != 0) {
            mChipOnce = 1;
        }
        if (Offset == 4) {
            Value |= Old & 0xFFFF0000U;
        }
        if (Offset == 0x10) {
            CHECK((mChip[1] & 6) == 0);            // never move the registers while they are in use
            Value = mBarStuck ? 0xFFFFFFFFU : (Value | 4);
        }
        *Target = Value;
        return;
    }
    if (Offset == 0x3008 && (Old & 1) != 0 && (Value & 1) == 0) {
        mPulses++;
        mRunning = 0;
        mDoorbell = 0;
        mLow[(BHI + 0x28) / 4] = mLow[(BHI + 0x2C) / 4] = mLow[(BHI + 0x30) / 4] = 0;
    }
    if (Offset == 0x74 && Value == 0) {
        mCleared74 = 1;
    }
    CHECK(Offset != BHI + 0x18 || Value != 0);
    *Target = Value;
    if (Offset == BHI + 0x18) {
        Doorbell(Value);
    }
}

int LoadMapBar(U32 Address) { CHECK(Address == 0x63F00000U); mMapped = !mMapFails; return mMapped; }

U64 LoadFillBuffer(LOAD_BUFFER Buffer)
{
    CHECK(!mRunning && mDoorbell == 0);
    if (mDownloads > 0) {
        mBusyWait[mDownloads] = mStalled;
    }
    mFilled[Buffer] = !mFillFails;
    return mFillFails ? 0 : 0x90000000U + 0x100000U * (U32)Buffer;
}

U32 LoadCheckBuffer(LOAD_BUFFER Buffer) { CHECK(mFilled[Buffer]); return 0; }

static void Reset(void)
{
    memset(mGcc, 0, sizeof(mGcc)); memset(mPort, 0, sizeof(mPort)); memset(mChip, 0, sizeof(mChip));
    memset(mSmmu, 0, sizeof(mSmmu)); memset(mLow, 0, sizeof(mLow)); memset(mHigh, 0, sizeof(mHigh));
    memset(mFilled, 0, sizeof(mFilled)); memset(mUsed, 0, sizeof(mUsed)); memset(mBusyWait, 0, sizeof(mBusyWait));
    mNow = 5000000; mDoorbell = mLoseLinkAt = 0; mLength = mFlushed = 0; mLog[0] = 0;
    mMapped = mDownloads = mRunning = mMapFails = mFillFails = mBarStuck = mStalled = mChipOnce = mCleared74 = mPulses = 0;
    mOutcome = Loads; mLowRails = mRestorable = 0; mDumps = mRestores = mFixes = 0;
    mFaultBlocks = mTired = mClears = 0;
    mForbidden = mBadBhi = mCycles = mCycleFixes = mWindowsBreaks = 0; mCycleResult = ChipCycleDone;
    mGcc[0x6B004 / 4] = 0xF8282000U; mGcc[0x6B014 / 4] = mGcc[0x6B01C / 4] = 0x220;
    mPort[0] = 0x010B17CBU; mPort[1] = 0x00100407U; mPort[6] = 0x00010100U; mPort[8] = 0x63F06030U;
    mPort[0x44 / 4] = 8; mPort[0x80 / 4] = 0xB0120008U; mPort[0x100 / 4] = 0x14820001U;
    mChip[0] = 0x110117CBU; mChip[1] = 0x00100400U; mChip[4] = 0x63F00004U; mChip[0x44 / 4] = 8;
    mChip[0x100 / 4] = 0x14820001U; mChip[0x78 / 4] = 0x00102810U; mChip[0x80 / 4] = 0x10120040U; mChip[0x54 / 4] = 0x17A10040U;
    mSmmu[0x20 / 4] = 0x4C017E57U; mSmmu[0x24 / 4] = 0x6000004AU;
    mSmmu[(0x800 + 86 * 4) / 4] = 0x80001C00U; mSmmu[(0x800 + 85 * 4) / 4] = 0x80001C01U;
    mSmmu[(0xC00 + 86 * 4) / 4] = mSmmu[(0xC00 + 85 * 4) / 4] = 0x49; mSmmu[BANK / 4] = 0x0A1F0000U;
    mLow[0x28 / 4] = BHI; mLow[0x3008 / 4] = 4; mHigh[0x3C][0x40270 / 4] = 4;
}

static void CheckRestored(U32 Command, U32 Bar, U32 ChipPower, U32 PortPower)
{
    CHECK((mChip[1] & 0xFFFF) == Command && (mPort[1] & 0xFFFF) == 0x407 && mChip[4] == Bar);
    CHECK(mChip[0x44 / 4] == ChipPower && mPort[0x44 / 4] == PortPower && !mRunning);
}

static int Has(const char *Text) { return strstr(mLog, Text) != NULL; }

static void Refused(const char *Text) { CHECK(LoadRun() == 1); CHECK(mRestores == 0 && mDumps == 0); CHECK(Has(Text) && !mChipOnce && mDownloads == 0); }

static void TestLoads(void)
{
    int I;

    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 3 && Has("result 1: LOADED after 339 ms") && Has("result 3: LOADED") && Has("finished\n"));
    for (I = 1; I <= 3; I++) { CHECK(mSessions[I] == I && mUsed[I] == (I == 2 ? BufferCached : BufferUncached)); }
    CHECK(mBusyWait[1] && mBusyWait[2] && !mStalled);
    CHECK(mCycles == 0 && mDumps == 1 && mRestores == 0 && Has("low supplies: 0"));
    CHECK(mPulses == 7);                           // the last one stops the loaded code
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestLikeWindows(void)
{
    mOutcome = LikeWindows;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 4 && Has("result 1: FAILED") && Has("status ffffffff err ef110000") && Has("result 3: FAILED"));
    CHECK(mClears == 0 && Has("result 5: not run"));
    CHECK(mCycles == 1 && Has("result 4: FAILED") && Has("config 080: Windows 10120040, fresh 10120000"));
    CHECK(mChip[0x80 / 4] == 0x10120040U && mChip[0x54 / 4] == 0x17A10040U);
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestCycleHelps(void)
{
    mOutcome = LikeWindows; mCycleFixes = 1; mChip[0x44 / 4] = 0xB;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 5 && mCycles == 1 && Has("result 4: LOADED") && Has("result 5: LOADED") && mSessions[5] == 5);
    CheckRestored(0x400, 0x63F00004U, 0xB, 8);
}
static void TestOldFaultBlocks(void)
{
    mFaultBlocks = mTired = 1; mSmmu[(BANK + 0x58) / 4] = 2; mSmmu[(BANK + 0x60) / 4] = 0xFB403000U;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 5 && mClears == 1 && mSmmu[(BANK + 0x58) / 4] == 0);
    CHECK(Has("result 3: FAILED") && Has("old memory fault: 00000002 at fb403000") && Has("memory fault is now: 00000000"));
    CHECK(Has("result 4: LOADED") && Has("result 5: LOADED") && !Has("result 5: not run"));
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestWindowsSettingsBreakIt(void)
{
    mOutcome = LikeWindows; mCycleFixes = mWindowsBreaks = 1;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 5 && Has("result 4: LOADED") && Has("result 5: FAILED"));
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestChipStaysAway(void)
{
    mOutcome = LikeWindows; mCycleResult = ChipCycleLost;
    CHECK(LoadRun() == 0);
    CHECK(mDownloads == 3 && mCycles == 1 && (mChip[1] & 6) == 0 && Has("nothing restored"));
}
static void TestFirmwareTestFailed(void)
{
    mOutcome = LikeWindows; mForbidden = 1;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 3 && mCycles == 0 && Has("result: switching the chip off and on was skipped"));
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestCycleRefused(void)
{
    mOutcome = LikeWindows; mCycleResult = ChipCycleRefused;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 3 && mCycles == 1 && Has("result of switching: 0"));
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestLowSupply(void)
{
    mOutcome = LikeWindows; mLowRails = 2; mRestorable = 2; mFixes = 1;
    CHECK(LoadRun() == 1);
    CHECK(mCycles == 1 && mDownloads == 6 && mRestores == 1 && mDumps == 2 && Has("low supplies: 2") && Has("restored 2, still low: 0"));
    CHECK(Has("result 3: FAILED") && Has("result 4: LOADED after 339 ms") && mUsed[4] == BufferUncached);
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestSupplyStaysLow(void)
{
    mOutcome = LikeWindows; mLowRails = 1;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 4 && mRestores == 1 && Has("restored 0, still low: 1"));
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestNoAnswer(void)
{
    mOutcome = NoAnswer;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 4 && Has("result 1: no answer after 1000 ms"));
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestNoPower(void) { mGcc[0x6B004 / 4] = 0; Refused("no power"); }
static void TestClockOff(void) { mGcc[0x6B010 / 4] = 0x80000000U; Refused("no power"); }
static void TestNoLink(void) { mPort[0x80 / 4] = 0x90120008U; Refused("root port is not"); }
static void TestOtherWindow(void) { mPort[8] = 0x60406040U; Refused("root port is not"); }
static void TestOtherBuses(void) { mPort[6] = 0; Refused("root port is not"); }
static void TestNoEntry(void) { mSmmu[(0x800 + 86 * 4) / 4] = 0; Refused("no usable entry for stream 1c00"); }
static void TestBlockedEntry(void) { mSmmu[(0xC00 + 85 * 4) / 4] = 0x200FF; Refused("cannot reach memory"); }
static void TestTranslation(void) { mSmmu[BANK / 4] |= 1; Refused("translation is on"); }
static void TestInUse(void) { mChip[1] = 0x00100406U; Refused("in use"); }
static void TestNoChip(void) { mChip[0] = 0xFFFFFFFFU; Refused("missing or in use"); }
static void TestMapFails(void) { mMapFails = 1; Refused("cannot be reached"); CheckRestored(0x400, 0x63F00004U, 8, 8); }
static void TestBarStuck(void) { mBarStuck = 1; Refused("cannot be reached"); }
static void TestSleepingDevices(void)
{
    mPort[0x44 / 4] = mChip[0x44 / 4] = 0xB; mPort[1] = 0x00100400U; mChip[4] = 4;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 3 && Has("result 3: LOADED"));
    CHECK((mPort[1] & 0xFFFF) == 0x400 && mChip[4] == 4 && mPort[0x44 / 4] == 0xB && mChip[0x44 / 4] == 0xB);
}
static void TestNoBuffer(void)
{
    mFillFails = 1;
    CHECK(LoadRun() == 1);
    CHECK(mDownloads == 0 && Has("no buffer"));
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}
static void TestLinkLostWhileLoading(void)
{
    mLoseLinkAt = mNow + 400000; mLowRails = mRestorable = 1;
    CHECK(LoadRun() == 0);
    CHECK(mRestores == 0 && mCycles == 0);
    CHECK(mDownloads == 1 && Has("LINK DOWN") && Has("result 1: link lost") && Has("buffers kept"));
}
static void TestLinkLostInReset(void)
{
    mLoseLinkAt = mNow + 30000;
    CHECK(LoadRun() == 0);
    CHECK(mDownloads == 0 && Has("LINK DOWN") && Has("chip not ready"));
}
static void TestBadBhi(void)
{
    mLow[0x28 / 4] = 0xFFFFFFFFU; mBadBhi = 1;
    CHECK(LoadRun() == 1);
    CHECK(mCycles == 1 && mDownloads == 2 && Has("bad bhi offset") && Has("result 4: LOADED"));
    CheckRestored(0x400, 0x63F00004U, 8, 8);
}

int main(void)
{
    static void (*const Tests[])(void) = {
        TestLoads, TestLikeWindows, TestCycleHelps, TestOldFaultBlocks, TestWindowsSettingsBreakIt, TestChipStaysAway, TestFirmwareTestFailed, TestCycleRefused, TestLowSupply, TestSupplyStaysLow, TestNoAnswer, TestNoPower, TestClockOff, TestNoLink, TestOtherWindow, TestOtherBuses,
        TestNoEntry, TestBlockedEntry, TestTranslation, TestInUse, TestNoChip, TestMapFails, TestBarStuck,
        TestSleepingDevices, TestNoBuffer, TestLinkLostWhileLoading, TestLinkLostInReset, TestBadBhi
    };
    size_t I;

    for (I = 0; I < sizeof(Tests) / sizeof(Tests[0]); I++) {
        int Before = mFailed;

        mFailed = 0;
        Reset();
        Tests[I]();
        CHECK(mFlushed == mLength);
        if (mFailed) { printf("scenario %u failed\n%.3000s\n", (unsigned)I + 1, mLog); }
        mFailed |= Before;
    }
    printf(mFailed ? "FAILED\n" : "all %u scenarios pass\n", (unsigned)(sizeof(Tests) / sizeof(Tests[0])));
    return mFailed;
}
