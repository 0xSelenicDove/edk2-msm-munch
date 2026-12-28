/*
 * Runs the munchpeek core against a simulated phone.  A read that could freeze the real one fails the test.
 *   cc -std=c11 -DPEEK_HOST_TEST -o t test_peekcore.c peekcore.c && ./t
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "peekcore.h"

#define GDSCR      0x6B004
#define TICK_US    1000

static U32  mGcc[0x91000 / 4], mParf[0x3000 / 4], mRp[0x400], mChipCfg[0x400], mSmmu[0x100000 / 4];
static U64  mNow, mOnUs, mPowerLostUs, mLinkLostUs, mStallUs, mNewFaultUs;
static int  mFails, mChipReads, mHostReads, mAlwaysOn, mMemoryBad, mWrites;
static char mLog[1 << 20];
static size_t mLen;

#define CHECK(c) do { if (!(c)) { printf("  FAIL line %d: %s\n", __LINE__, #c); mFails++; } } while (0)

static int Powered(void) { return (mGcc[GDSCR / 4] & 0x80000000U) != 0 && (mGcc[0x6B024 / 4] & 0x80000000U) == 0; }
static int LinkUp(void) { return (mRp[0x80 / 4] & 0x20000000U) != 0; }

// The chip is being reset by its driver (with a margin of 20 ms on both sides).
static int InReset(void)
{
    static const U64 Attempts[] = { 300000, 2340000, 4380000 };
    size_t I;

    for (I = 0; mOnUs != 0 && mNow >= mOnUs && I < 3; I++) {
        if (mNow - mOnUs + 20000 >= Attempts[I] && mNow - mOnUs <= Attempts[I] + 180000) {
            return 1;
        }
    }
    return 0;
}

U32 PeekRead(PEEK_REGION Region, U32 Offset)
{
    if (Region != RegionGcc) {
        CHECK(Powered());
        mHostReads++;
    }
    switch (Region) {
    case RegionGcc:      CHECK(Offset < sizeof(mGcc));   return mGcc[Offset / 4];
    case RegionParf:     CHECK(Offset < sizeof(mParf));  return mParf[Offset / 4];
    case RegionRootPort: CHECK(Offset < sizeof(mRp));    return mRp[Offset / 4];
    case RegionSmmu:     CHECK(Offset < sizeof(mSmmu));  return mSmmu[Offset / 4];
    default:
        CHECK(Offset < sizeof(mChipCfg));
        CHECK(LinkUp());
        CHECK(!InReset());
        mChipReads++;
        return mChipCfg[Offset / 4];
    }
}

void PeekClearFault(U32 Offset, U32 Value)
{
    CHECK(Powered());
    CHECK(Offset == 0xC9058);
    CHECK(mOnUs == 0 || mNow < mOnUs);            // before the driver starts
    mWrites++;
    mSmmu[Offset / 4] &= ~Value;                  // write 1 to clear
}

int PeekCompareMemory(PEEK_MEMORY *Result)
{
    memset(Result, 0, sizeof(*Result));
    if (mMemoryBad) {
        Result->Different = 3;
        Result->FirstOffset = 0xC000;
        Result->LastOffset = 0xC008;
    }
    return 1;
}

void PeekLog(const char *Format, ...)
{
    va_list Args;

    va_start(Args, Format);
    mLen += (size_t)vsnprintf(mLog + mLen, sizeof(mLog) - mLen, Format, Args);
    va_end(Args);
    CHECK(mLen < 400 * 1024);                     // the driver keeps 512 KB
}

void PeekFlush(void) { }

static int Logged(const char *Text) { return strstr(mLog, Text) != NULL; }

static void Reset(void)
{
    memset(mGcc, 0, sizeof(mGcc)); memset(mParf, 0, sizeof(mParf)); memset(mRp, 0, sizeof(mRp));
    memset(mChipCfg, 0, sizeof(mChipCfg)); memset(mSmmu, 0, sizeof(mSmmu)); memset(mLog, 0, sizeof(mLog));
    mLen = 0; mNow = 1000000; mChipReads = mHostReads = mAlwaysOn = mMemoryBad = mWrites = 0;
    mOnUs = mNow + 3000000; mPowerLostUs = mLinkLostUs = mStallUs = mNewFaultUs = 0;
    mGcc[GDSCR / 4] = 0xF8282000; mGcc[0x6B014 / 4] = 0x80000002;      // idle, hardware gated
    mRp[0] = 0x010B17CB; mRp[1] = 0x00100006; mRp[0x80 / 4] = 0xB0120040;
    mChipCfg[0] = 0x110117CB; mChipCfg[1] = 0x00100000; mChipCfg[0x78 / 4] = 0x2810;
    mSmmu[0x20 / 4] = 0x4C017E57; mSmmu[0x24 / 4] = 0x6000004A;
    mSmmu[(0x800 + 85 * 4) / 4] = 0x80001C01; mSmmu[(0xC00 + 85 * 4) / 4] = 73;
    mSmmu[(0x800 + 4 * 4) / 4] = 0x84020820;
    mSmmu[0xC9000 / 4] = 0x0A1F0000;
}

// Returns the number of samples.
static int Run(void)
{
    int Ticks = 0;

    PeekStart(mNow);
    while (PeekTick(mNow)) {
        Ticks++;
        CHECK(Ticks < 40000);
        if (Ticks >= 40000) {
            break;
        }
        mNow += TICK_US;
        if (mStallUs != 0 && mNow == mOnUs + 600000) {
            mNow += mStallUs;
        }
        mChipCfg[1] = (mAlwaysOn || (mOnUs != 0 && mNow >= mOnUs)) ? 0x00100006 : 0x00100000;
        if (mPowerLostUs != 0 && mNow >= mPowerLostUs) {
            mGcc[GDSCR / 4] &= 0x7FFFFFFFU;
        }
        if (mNewFaultUs != 0 && mNow >= mNewFaultUs) {
            mSmmu[0xC9058 / 4] = 2;
        }
        if (mLinkLostUs != 0 && mNow >= mLinkLostUs) {
            mRp[0x80 / 4] &= ~0x20000000U;
        }
        mRp[0x728 / 4]++;                         // a register that changes all the time must not fill the log
    }
    return Ticks;
}

int main(void)
{
    int Before;

    Reset(); Run();                               // normal run
    CHECK(Logged("Windows switched the chip on") && Logged("finished") && Logged("image is complete"));
    CHECK(Logged("chip 078 = 00002810") && Logged("smmu c9000 = 0a1f0000") && !Logged("skipped"));
    CHECK(!Logged("NO entry") && !Logged("table is full") && !Logged("LOST"));

    CHECK(mWrites == 0 && Logged("no old fault"));

    Reset(); mSmmu[0xC9058 / 4] = 2; Run();       // an old fault: cleared once
    CHECK(mWrites == 1 && Logged("clearing old fault 00000002") && Logged("fault status is now 00000000"));

    Reset(); mSmmu[0xC9058 / 4] = 2; mNewFaultUs = mOnUs + 500000; Run();        // a new one is only logged
    CHECK(mWrites == 1 && Logged("smmu c9058 00000000 -> 00000002"));

    Reset(); mGcc[GDSCR / 4] = 0; mSmmu[0xC9058 / 4] = 2; Run();          // no power at all: only GCC may be read
    CHECK(mHostReads == 0 && mWrites == 0 && Logged("did not restart"));

    Reset(); mGcc[0x6B024 / 4] = 0x80000000U; Run();                   // one clock off
    CHECK(mHostReads == 0);

    Reset(); mPowerLostUs = mOnUs + 100000; Run();                     // power goes away during the attempt
    CHECK(Logged("LOST power"));

    Reset(); mLinkLostUs = mOnUs + 100000; Run();                      // link drops
    Before = mChipReads;
    CHECK(Before > 0 && Logged("rp 00080 b0120040 -> 90120040"));

    Reset(); mOnUs = 0; Run();                    // the Wi-Fi driver never starts
    CHECK(Logged("did not restart"));

    Reset(); mStallUs = 1700000; Run();           // the thread is held up past two snapshots
    CHECK(Logged("chip snapshot skipped"));

    Reset(); mSmmu[(0x800 + 85 * 4) / 4] = 0; mSmmu[0xC9058 / 4] = 2; Run();   // entry is gone
    CHECK(Logged("NO entry") && mWrites == 0);

    Reset(); mMemoryBad = 1; Run();
    CHECK(Logged("memory: 3 words differ, first 0c000"));

    Reset(); mSmmu[(0xC00 + 85 * 4) / 4] = 0x100FF; mSmmu[0xC9058 / 4] = 2; Run();   // no context bank
    CHECK(!Logged("smmu c9000") && mWrites == 0);

    Reset(); mAlwaysOn = 1; mOnUs = 0; Run();     // never seen off: no snapshots at unknown moments
    CHECK(Logged("did not restart") && !Logged("configuration space"));

    printf(mFails ? "FAILED\n" : "all 13 scenarios pass\n");
    return mFails != 0;
}
