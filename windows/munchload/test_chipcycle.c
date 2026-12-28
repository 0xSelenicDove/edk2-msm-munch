/*
 * Simulated PCIe port, pins and chip for MunchChipCycle.c: fails on every access that could freeze the real phone.
 * cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o t test_chipcycle.c <path>/MunchChipCycle.c
 */
#include <stdio.h>
#include <string.h>
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchChipCycle.h"
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchPowerDump.h"

#define CHECK(x) do { if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); mFailed = 1; } } while (0)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define EN 0x0F914004U
#define PERST 0x0F94F004U
#define UP 0x20000000U

enum { ForgetNothing, ForgetSettings, ForgetAll };

static unsigned int mPort[0x1000 / 4], mAtu[0x400 / 4], mPortBefore[0x1000 / 4], mAtuBefore[0x400 / 4];
static unsigned int mPins[4], mSys, mLtssm, mNow, mOffAt, mOnAt, mReleasedAt, mLinkAt, mUpAt, mWrites, mCycles;
static int          mFailed, mForget, mNoLink, mNoChip, mStuck, mSlowId;
static char         mLog[20000];

static void LinkDown(void)
{
    static const unsigned int Settings[] = { 0x04, 0x18, 0x1C, 0x20, 0x24, 0x78, 0x80, 0x114 };
    size_t                    I;

    if ((mPort[0x80 / 4] & UP) == 0) {
        return;
    }
    mPort[0x80 / 4] &= ~UP;
    if (mForget != ForgetNothing) {
        for (I = 0; I < COUNT(Settings); I++) { mPort[Settings[I] / 4] = (Settings[I] == 4 || Settings[I] == 0x78) ? 0x00100000U : 0; }
        memset(mAtu, 0, sizeof(mAtu));
    }
    if (mForget == ForgetAll) { mPort[2] = 0xFF000000U; }
}

static unsigned int *Pin(unsigned int Address)
{
    switch (Address) {
    case EN - 4: return &mPins[0];
    case EN: return &mPins[1];
    case PERST - 4: return &mPins[2];
    case PERST: return &mPins[3];
    default: return NULL;
    }
}

unsigned int PowerRead(unsigned int Address)
{
    CHECK((Address & 3) == 0);
    if (Pin(Address) != NULL) { return *Pin(Address); }
    if (Address == 0x01C00000U) { return mSys; }
    if (Address == 0x01C001B0U) { return mLtssm; }
    if (Address >= 0x60000000U && Address < 0x60001000U) { return mPort[(Address & 0xFFF) / 4]; }
    if (Address >= 0x60001000U && Address < 0x60001400U) {
        CHECK((mSys & 0x04000000U) == 0);         // hidden otherwise
        return mAtu[(Address & 0x3FF) / 4];
    }
    CHECK(Address == 0x60100000U);
    CHECK((mPort[0x80 / 4] & UP) != 0 && (mSys & 0x04000000U) != 0);   // link up, windows hidden again
    CHECK(mNow - mUpAt >= 100000 && memcmp(mAtu, mAtuBefore, sizeof(mAtu)) == 0);
    CHECK(mPort[0x20 / 4] == mPortBefore[0x20 / 4] && mPort[0x18 / 4] == mPortBefore[0x18 / 4]);
    if (mSlowId > 0) { mSlowId--; return 0xFFFFFFFFU; }
    return mNoChip ? 0xFFFFFFFFU : 0x110117CBU;
}

static void PinWrite(unsigned int Address, unsigned int Value)
{
    CHECK((Address == EN || Address == PERST) && (Value == 0 || Value == 2));   // never the pin's set-up
    if (Address == PERST && Value == 0) { LinkDown(); }
    if (Address == PERST && Value != 0) { CHECK(mPins[1] == 2 && mNow - mOnAt >= 100000); mReleasedAt = mNow; }
    if (Address == EN && Value == 0) { CHECK(mPins[3] == 0 && (mLtssm & 0x100) == 0); mOffAt = mNow; }
    if (Address == EN && Value != 0) { CHECK(mNow - mOffAt >= 100000 && mPins[3] == 0); mOnAt = mNow; mCycles++; }
    *Pin(Address) = Value;
}

void PowerWrite(unsigned int Address, unsigned int Value)
{
    mWrites++;
    if (Pin(Address) != NULL) { PinWrite(Address, Value); return; }
    if (Address == 0x01C00000U) { CHECK((Value | 0x04000000U) == 0x4400365EU); mSys = Value; mWrites--; return; }
    if (Address == 0x01C001B0U) {
        CHECK((Value | 0x100) == 0x111);
        if ((Value & 0x100) != 0) { CHECK(mPins[3] == 2 && mNow - mReleasedAt >= 100000); mLinkAt = mNow + 20000; }
        mLtssm = Value;
        return;
    }
    if (Address >= 0x60000000U && Address < 0x60001000U) {
        unsigned int Offset = Address & 0xFFF;

        CHECK(Offset != 4 || (Value >> 16) == 0);
        CHECK((Offset != 0x78 && Offset != 0x80 && Offset != 0x1C) || (Value >> 16) == 0);
        CHECK(Offset != 0x44 || (Value & 0x8000) == 0);
        CHECK(Offset != 0 && Offset != 8 && Offset < 0x200);
        if (mStuck) { return; }
        if (Offset == 4 || Offset == 0x1C || Offset == 0x78 || Offset == 0x80) {
            Value |= mPort[Offset / 4] & 0xFFFF0000U;
        }
        mPort[Offset / 4] = Value;
        return;
    }
    CHECK(Address >= 0x60001000U && Address < 0x60001400U && (mSys & 0x04000000U) == 0);
    if ((Address & 0x1FF) == 4) {                 // enabled last
        unsigned int Base = (Address & 0x200) / 4;

        CHECK(mAtu[Base + 2] == mAtuBefore[Base + 2] && mAtu[Base + 5] == mAtuBefore[Base + 5] && mAtu[Base] == mAtuBefore[Base]);
    }
    mAtu[(Address & 0x3FF) / 4] = Value;
}

void PowerDelayUs(unsigned int Us)
{
    mNow += Us;
    if (mLinkAt != 0 && mNow >= mLinkAt && !mNoLink) {
        mLinkAt = 0;
        mUpAt = mNow;
        mPort[0x80 / 4] |= 0x90120000U | UP;
    }
}

void PowerLog(const char *Name, unsigned int Number, const unsigned int *Values, unsigned int Count)
{
    size_t Length = strlen(mLog);

    CHECK(Count >= 1);
    snprintf(mLog + Length, sizeof(mLog) - Length, "%s %x: %x\n", Name, Number, Values[0]);
}

static void Reset(void)
{
    memset(mPort, 0, sizeof(mPort)); memset(mAtu, 0, sizeof(mAtu));
    mPort[0] = 0x010B17CBU; mPort[1] = 0x00100407U; mPort[2] = 0x06040000U; mPort[6] = 0x00010100U; mPort[7] = 0xF0;
    mPort[8] = 0x63F06030U; mPort[9] = 0x0001FFF1U; mPort[0x3C / 4] = 0xFF; mPort[0x44 / 4] = 8;
    mPort[0x78 / 4] = 0x00102810U; mPort[0x80 / 4] = 0xB0120008U; mPort[0x114 / 4] = 0xE000; mPort[0x710 / 4] = 0x00010120U;
    mAtu[0] = 4; mAtu[1] = 0x80000000U; mAtu[2] = 0x60100000U; mAtu[4] = 0x601FFFFFU; mAtu[5] = 0x01000000U;
    mAtu[0x81] = 0x80000000U; mAtu[0x82] = 0x60300000U; mAtu[0x84] = 0x63FFFFFFU; mAtu[0x85] = 0x60300000U;
    memcpy(mPortBefore, mPort, sizeof(mPort)); memcpy(mAtuBefore, mAtu, sizeof(mAtu));
    mPins[0] = 0x3C1; mPins[2] = 0x201; mPins[1] = mPins[3] = 3;
    mSys = 0x4400365EU; mLtssm = 0x111; mNow = 1000; mOffAt = mOnAt = mReleasedAt = mLinkAt = mUpAt = mWrites = mCycles = 0;
    mForget = mNoLink = mNoChip = mStuck = mSlowId = 0; mLog[0] = 0;
}

static int  Has(const char *Text) { return strstr(mLog, Text) != NULL; }
static void Same(void)
{
    CHECK(memcmp(mPort, mPortBefore, sizeof(mPort)) == 0 && memcmp(mAtu, mAtuBefore, sizeof(mAtu)) == 0);
    CHECK(mSys == 0x4400365EU && mLtssm == 0x111 && mPins[1] >= 2 && mPins[3] >= 2);
}
static void Refused(void) { CHECK(ChipPowerCycle() == ChipCycleRefused && mWrites == 0 && mSys == 0x4400365EU && Has("cycle refused")); }

static void TestKeeps(void) { CHECK(ChipPowerCycle() == ChipCycleDone && mCycles == 1 && !Has("changed")); Same(); }
static void TestForgets(void)
{
    mForget = ForgetSettings;
    CHECK(ChipPowerCycle() == ChipCycleDone && Has("port changed 20: 63f06030") && Has("window changed 4: 80000000"));
    Same();
}
static void TestControllerReset(void)
{
    mForget = ForgetAll;
    CHECK(ChipPowerCycle() == ChipCycleLost && Has("port was reset 8: 6040000") && !Has("changed"));
}
static void TestStuck(void) { mForget = ForgetSettings; mStuck = 1; CHECK(ChipPowerCycle() == ChipCycleLost && Has("port stays")); }
static void TestNoLink(void) { mNoLink = 1; CHECK(ChipPowerCycle() == ChipCycleLost && Has("link stays down")); }
static void TestNoChip(void) { mNoChip = 1; CHECK(ChipPowerCycle() == ChipCycleLost && Has("no chip 0: ffffffff")); }
static void TestSlowChip(void) { mSlowId = 20; CHECK(ChipPowerCycle() == ChipCycleDone); Same(); }
static void TestLinkDownBefore(void) { mPort[0x80 / 4] &= ~UP; Refused(); }
static void TestPinNotOutput(void) { mPins[2] = 1; Refused(); }
static void TestPinOtherFunction(void) { mPins[0] |= 4; Refused(); }
static void TestChipOffBefore(void) { mPins[1] = 0; Refused(); }
static void TestLinkControlOff(void) { mLtssm = 0x11; Refused(); }
static void TestNoWindow(void) { mAtu[0x81] = 0; Refused(); }

int main(void)
{
    static void (*const Tests[])(void) = {
        TestKeeps, TestForgets, TestControllerReset, TestStuck, TestNoLink, TestNoChip, TestSlowChip,
        TestLinkDownBefore, TestPinNotOutput, TestPinOtherFunction, TestChipOffBefore, TestLinkControlOff, TestNoWindow
    };
    size_t I;

    for (I = 0; I < COUNT(Tests); I++) {
        int Before = mFailed;

        mFailed = 0;
        Reset();
        Tests[I]();
        if (mFailed) { printf("scenario %u failed\n%.1500s\n", (unsigned)I + 1, mLog); }
        mFailed |= Before;
    }
    printf(mFailed ? "FAILED\n" : "all %u scenarios pass\n", (unsigned)COUNT(Tests));
    return mFailed;
}
