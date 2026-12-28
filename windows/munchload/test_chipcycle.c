/*
 * Simulated PCIe port, PHY, pins and chip for MunchChipCycle.c: fails on every access that could freeze the real phone.
 * As on the phone, the port reports the old link until the controller is reset.
 * cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o t test_chipcycle.c <path>/MunchChipCycle.c
 */
#include <stdio.h>
#include <string.h>
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchChipCycle.h"
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchPciePhySeq.h"
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchPowerDump.h"

#define CHECK(x) do { if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); mFailed = 1; } } while (0)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define EN 0x0F914004U
#define PERST 0x0F94F004U
#define UP 0x20000000U
#define PORT(offset) mPort[(offset) / 4]
#define PARF(offset) mParf[(offset) / 4]
#define RESET_CONTROLLER 1
#define RESET_PHY 2

static unsigned int mPort[0x1000 / 4], mAtu[0x400 / 4], mParf[0x1004 / 4], mPhy[0x1000 / 4], mPhyBefore[0x1000 / 4];
static unsigned int mPortBefore[0x1000 / 4], mAtuBefore[0x400 / 4], mParfBefore[0x1004 / 4], mBarMask, mPins[4];
static unsigned int mSid[0xC04 / 4], mSidBefore[0xC04 / 4];
static unsigned int mNow, mOffAt, mOnAt, mReleasedAt, mResetAt, mReadyAt, mLinkAt, mUpAt, mWrites, mCycles, mResets, mInReset;
static int          mFailed, mNoLink, mNoChip, mSlowId, mDeadPhy, mDeadTable, mLocked, mForgetful, mWasReset, mLinkIsNew;
static char         mLog[20000];

static int PhyReady(void) { return !mDeadPhy && memcmp(mPhy, mPhyBefore, sizeof(mPhy)) == 0; }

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

static void ControllerDefaults(void)
{
    memset(mPort, 0, sizeof(mPort)); memset(mAtu, 0, sizeof(mAtu)); memset(mParf, 0, sizeof(mParf));
    PORT(0) = 0x010B17CBU; PORT(4) = 0x00100000U; PORT(8) = 0xFF000000U; PORT(0xC) = 0x00010000U; PORT(0x44) = 8;
    PORT(0x78) = 0x00102810U; PORT(0x80) = 0x10010008U; PORT(0x710) = 0x00070120U; PORT(0x80C) = 0x00000200U;
    memset(mSid, 0, sizeof(mSid)); mSid[3] = 0x77;    // the reset loses the table; a leftover must go away too
    mBarMask = 0xFFFFF000U; PARF(0) = 0x2000361CU; PARF(0x1B0) = 0x11; mWasReset = 1;
}

unsigned int PowerRead(unsigned int Address)
{
    CHECK((Address & 3) == 0);
    if (Pin(Address) != NULL) { return *Pin(Address); }
    if (Address == 0x0016B000U) { return mInReset & RESET_CONTROLLER ? 1 : 0; }
    if (Address == 0x0016C01CU) { return mInReset & RESET_PHY ? 1 : 0; }
    CHECK(mInReset == 0 && (mResetAt == 0 || mNow - mResetAt >= 2500));   // would hang the bus
    if (Address >= 0x01C00000U && Address <= 0x01C01000U) { return mParf[(Address & 0x1FFF) / 4]; }
    if (Address >= 0x01C02000U && Address <= 0x01C02C00U) { return mSid[(Address & 0xFFF) / 4]; }
    if (Address >= 0x01C06000U && Address < 0x01C07000U) {
        return Address == 0x01C06814U ? (PhyReady() ? 0xA6 : 0xE6) : mPhy[(Address & 0xFFF) / 4];
    }
    CHECK(PARF(0x1000) == 4 && (PARF(0) & 0xFFFF) == 0x365E);
    if (Address >= 0x60000000U && Address < 0x60001000U) { return mPort[(Address & 0xFFF) / 4]; }
    if (Address >= 0x60001000U && Address < 0x60001400U) {
        CHECK((PARF(0) & 0x04000000U) == 0);      // hidden otherwise
        return mAtu[(Address & 0x3FF) / 4];
    }
    CHECK(Address == 0x60100000U);
    CHECK((PORT(0x80) & UP) != 0 && memcmp(mAtu, mAtuBefore, sizeof(mAtu)) == 0);
    CHECK(!mLinkIsNew || mNow - mUpAt >= 100000);
    CHECK(memcmp(mParf, mParfBefore, sizeof(mParf)) == 0);
    CHECK(PORT(0x20) == mPortBefore[8] && PORT(0x18) == mPortBefore[6]);
    if (mSlowId > 0) { mSlowId--; return 0xFFFFFFFFU; }
    return (mNoChip || !mLinkIsNew) ? 0xFFFFFFFFU : 0x110117CBU;
}

static void PinWrite(unsigned int Address, unsigned int Value)
{
    CHECK((Address == EN || Address == PERST) && (Value == 0 || Value == 2));   // never the pin's set-up
    if (Address == PERST && Value == 0) { PORT(0x80) = 0xB0110008U; }           // seen on the phone: looks up
    if (Address == PERST && Value != 0) { CHECK(mPins[1] == 2 && mNow - mOnAt >= 100000 && PhyReady()); mReleasedAt = mNow; }
    if (Address == EN && Value == 0) { CHECK(mPins[3] == 0 && (PARF(0x1B0) & 0x100) == 0); mOffAt = mNow; }
    if (Address == EN && Value != 0) { CHECK(mNow - mOffAt >= 100000 && mPins[3] == 0); mOnAt = mNow; mCycles++; }
    *Pin(Address) = Value;
}

static void ResetWrite(unsigned int Bit, unsigned int Value)
{
    CHECK(Value <= 1 && mPins[3] == 0 && mPins[1] == 2);
    if (Value == 1) {
        mInReset |= Bit; mResetAt = mNow; mResets++;
        return;
    }
    CHECK(mNow - mResetAt >= 1000);
    mInReset &= ~Bit;
    if (Bit == RESET_CONTROLLER) { ControllerDefaults(); } else { memset(mPhy, 0, sizeof(mPhy)); }
    if (mInReset == 0) { mResetAt = mNow; }
}

static void ParfWrite(unsigned int Offset, unsigned int Value)
{
    if (Offset == 0x1B0 && (Value & 0x100) != 0) {
        CHECK(mPins[3] == 2 && mNow - mReleasedAt >= 100000 && PhyReady() && Value == 0x111);
        CHECK(memcmp(mSid, mSidBefore, sizeof(mSid)) == 0);
        CHECK(PORT(8) == 0x06040000U && (PORT(4) & 6) == 6 && PORT(0x18) == mPortBefore[6]);
        mLinkAt = mNow + 2000;
    }
    CHECK(Offset != 0 || (Value & ~0x44000000U) == 0x365E);
    mParf[Offset / 4] = Value;
}

static void PortWrite(unsigned int Offset, unsigned int Value)
{
    int Unlocked = (PORT(0x8BC) & 1) != 0;

    CHECK(mWasReset);                             // Windows' settings are never touched before that
    CHECK(Offset != 4 || (Value >> 16) == 0);
    CHECK((Offset != 0x78 && Offset != 0x80 && Offset != 0x1C) || (Value >> 16) == 0);
    CHECK(Offset != 0x44 || (Value & 0x8000) == 0);
    CHECK((Offset != 8 && Offset != 0x710 && Offset != 0x80C) || Unlocked);
    if (Offset == 0x10 || Offset == 0x14) {
        if ((PORT(0xFC4) & 1) != 0) { CHECK(Unlocked); mBarMask = Offset == 0x10 ? Value : mBarMask; return; }
        PORT(Offset) = Offset == 0x10 && mBarMask != 0 ? 4 : 0;
        return;
    }
    if ((mLocked && Offset == 8) || (mForgetful != 0 && Offset == (unsigned int)mForgetful)) { return; }
    if (Offset == 4 || Offset == 0x1C || Offset == 0x78 || Offset == 0x80) { Value |= PORT(Offset) & 0xFFFF0000U; }
    PORT(Offset) = Value;
}

void PowerWrite(unsigned int Address, unsigned int Value)
{
    mWrites++;
    if (Pin(Address) != NULL) { PinWrite(Address, Value); return; }
    if (Address == 0x0016B000U) { ResetWrite(RESET_CONTROLLER, Value); return; }
    if (Address == 0x0016C01CU) { ResetWrite(RESET_PHY, Value); return; }
    CHECK(mInReset == 0 && (mResetAt == 0 || mNow - mResetAt >= 2500));
    if (Address >= 0x01C00000U && Address <= 0x01C01000U) {
        if (Address == 0x01C00000U && !mWasReset) { mWrites--; }                // opens and closes the windows
        ParfWrite(Address & 0x1FFF, Value);
        return;
    }
    if (Address >= 0x01C02000U && Address <= 0x01C02C00U) {
        CHECK(mWasReset && (Address < 0x01C02400U || Address == 0x01C02C00U));
        mSid[(Address & 0xFFF) / 4] = mDeadTable ? 0 : Value;
        return;
    }
    if (Address >= 0x01C06000U && Address < 0x01C07000U) { CHECK(mWasReset); mPhy[(Address & 0xFFF) / 4] = Value; return; }
    if (Address >= 0x60000000U && Address < 0x60001000U) { PortWrite(Address & 0xFFF, Value); return; }
    CHECK(Address >= 0x60001000U && Address < 0x60001400U && (PARF(0) & 0x04000000U) == 0 && mWasReset);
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
        mLinkIsNew = 1;
        PORT(0x80) = (PORT(0x80) & 0xFFFFU) | 0xB0120000U;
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
    static const unsigned int Blockers[] = { 0x360, 0x368, 0x370, 0x378, 0x380, 0x398, 0x3A0, 0x3A8, 0x3B0 };
    size_t                    I;

    ControllerDefaults(); memset(mPhy, 0, sizeof(mPhy));
    for (I = 0; I < COUNT(mPhySeq); I++) { mPhy[mPhySeq[I].Offset / 4] = mPhySeq[I].Value; }
    memcpy(mPhyBefore, mPhy, sizeof(mPhy));
    PORT(4) = 0x00100407U; PORT(8) = 0x06040000U; PORT(0x18) = 0x00010100U; PORT(0x1C) = 0xF0; PORT(0x20) = 0x63F06030U;
    PORT(0x24) = 0x0001FFF1U; PORT(0x3C) = 0xFF; PORT(0x80) = 0xB0120008U; PORT(0x114) = 0xE000;
    PORT(0x710) = 0x00010120U; PORT(0x80C) = 0x00000100U; mBarMask = 0;
    mAtu[0] = 4; mAtu[1] = 0x80000000U; mAtu[2] = 0x60100000U; mAtu[4] = 0x601FFFFFU; mAtu[5] = 0x01000000U;
    mAtu[0x81] = 0x80000000U; mAtu[0x82] = 0x60300000U; mAtu[0x84] = 0x63FFFFFFU; mAtu[0x85] = 0x60300000U;
    PARF(0) = 0x4400365EU; PARF(0x1B0) = 0x111; PARF(0x1000) = 4; PARF(0x40) = 0x900; PARF(0x174) = 0x13;
    PARF(0x1A8) = 0x80000014U; PARF(0x16C) = PARF(0x358) = 0x04000000U;
    for (I = 0; I < COUNT(Blockers); I++) { PARF(Blockers[I]) = 0x60001000U + (unsigned int)I; }
    memset(mSid, 0, sizeof(mSid)); mSid[0x15] = 0x01000100U; mSid[0xC00 / 4] = 0x10; memcpy(mSidBefore, mSid, sizeof(mSid));
    memcpy(mPortBefore, mPort, sizeof(mPort)); memcpy(mAtuBefore, mAtu, sizeof(mAtu)); memcpy(mParfBefore, mParf, sizeof(mParf));
    mPins[0] = 0x3C1; mPins[2] = 0x201; mPins[1] = mPins[3] = 3; mNow = 1000;
    mOffAt = mOnAt = mReleasedAt = mResetAt = mReadyAt = mLinkAt = mUpAt = mWrites = mCycles = mResets = mInReset = 0;
    mNoLink = mNoChip = mSlowId = mDeadPhy = mDeadTable = mLocked = mForgetful = mWasReset = mLinkIsNew = 0; mLog[0] = 0;
}

static int  Has(const char *Text) { return strstr(mLog, Text) != NULL; }
static void Same(void)
{
    CHECK(memcmp(mSid, mSidBefore, sizeof(mSid)) == 0);
    CHECK(memcmp(mPort, mPortBefore, sizeof(mPort)) == 0 && memcmp(mAtu, mAtuBefore, sizeof(mAtu)) == 0);
    CHECK(memcmp(mParf, mParfBefore, sizeof(mParf)) == 0 && mBarMask == 0 && mPins[1] == 2 && mPins[3] == 2);
}
static void Lost(const char *Text) { CHECK(ChipPowerCycle() == ChipCycleLost && Has(Text)); }
static void Refused(void)
{
    CHECK(ChipPowerCycle() == ChipCycleRefused && mWrites == 0 && !mWasReset && PARF(0) == 0x4400365EU && Has("cycle refused"));
}

static void TestWorks(void) { CHECK(ChipPowerCycle() == ChipCycleDone && mCycles == 1 && mResets == 2 && !Has("did not take")); Same(); }
static void TestSlowChip(void) { mSlowId = 20; CHECK(ChipPowerCycle() == ChipCycleDone); Same(); }
static void TestMinorSettingLost(void) { mForgetful = 0x114; CHECK(ChipPowerCycle() == ChipCycleDone && Has("did not take 114")); }
static void TestWindowLost(void) { mForgetful = 0x20; Lost("did not take 20"); CHECK((PARF(0x1B0) & 0x100) == 0); }
static void TestLocked(void) { mLocked = 1; Lost("port is different 8"); CHECK((PARF(0x1B0) & 0x100) == 0); }
static void TestDeadPhy(void) { mDeadPhy = 1; Lost("phy not ready"); CHECK(mPins[3] == 0); }
static void TestDeadTable(void) { mDeadTable = 1; Lost("table did not take 15"); CHECK(mPins[3] == 0 && (PARF(0x1B0) & 0x100) == 0); }
static void TestNoLink(void) { mNoLink = 1; Lost("link stays down"); }
static void TestNoChip(void) { mNoChip = 1; Lost("no chip 0: ffffffff"); }
static void TestLinkDownBefore(void) { PORT(0x80) &= ~UP; Refused(); }
static void TestPinNotOutput(void) { mPins[2] = 1; Refused(); }
static void TestPinOtherFunction(void) { mPins[0] |= 4; Refused(); }
static void TestChipOffBefore(void) { mPins[1] = 0; Refused(); }
static void TestLinkControlOff(void) { PARF(0x1B0) = 0x11; Refused(); }
static void TestNoWindow(void) { mAtu[0x81] = 0; Refused(); }

int main(void)
{
    static void (*const Tests[])(void) = {
        TestWorks, TestSlowChip, TestMinorSettingLost, TestWindowLost, TestLocked, TestDeadPhy, TestDeadTable, TestNoLink, TestNoChip,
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
