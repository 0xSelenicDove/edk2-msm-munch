/*
 * Simulated PMIC arbiter and power controller for MunchPowerDump.c.
 * cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o t test_powerdump.c <path>/MunchPowerDump.c
 */
#include <stdio.h>
#include <string.h>
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchPowerDump.h"

#define CHECK(x) do { if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); mFailed = 1; } } while (0)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define APIDS 60U
#define TCS 0x18220D00U

typedef struct { unsigned int Page, Millivolt, On, Resource; } RAIL;

static const RAIL mNormal[] = {                   // SID << 8 | page, as the firmware sets them
    { 0x123, 950, 1, 0x40200 }, { 0x11D, 1800, 1, 0x40000 }, { 0x120, 1904, 1, 0x40100 },
    { 0x529, 1352, 1, 0x40400 }, { 0x144, 880, 1, 0x41800 }, { 0x148, 1200, 1, 0x41B00 },
};
static RAIL         mRails[COUNT(mNormal)];
static unsigned int mTcs[0x3000 / 4], mResult[APIDS], mStatus[APIDS], mVersion, mBusy, mLines, mReads, mVotes;
static unsigned int mUs, mStride, mFirst;
static int          mFailed, mDeadPmic, mDeadRpmh, mBrokenApid, mPmicError, mVoltageFirst[COUNT(mNormal)];
static char         mLog[100000];

// Rail I sits at APID 10 + I; the other APIDs belong to something else.
static unsigned int Map(unsigned int Apid)
{
    if (Apid >= 10 && Apid < 10 + COUNT(mRails) && (int)Apid != mBrokenApid) {
        return mRails[Apid - 10].Page << 8;
    }
    return Apid == 0 ? 0 : (0xF00U + Apid) << 8;
}

unsigned int PowerRead(unsigned int Address)
{
    CHECK((Address & 3) == 0);
    if (Address >= 0x100000U && Address < 0x191000U) { return 0x1234; }
    if (Address >= 0x0F900000U && Address < 0x0F980000U) { CHECK((Address & 0xFFF) <= 4); return 2; }
    if (Address == 0x0C440004U) { return APIDS; }
    if (Address >= 0x0C440900U && Address < 0x0C440900U + APIDS * 4) { return Map((Address - 0x0C440900U) / 4); }
    if (Address >= 0x0E600000U && Address < 0x0E600000U + APIDS * 0x80) {
        unsigned int Apid = (Address - 0x0E600000U) / 0x80;

        CHECK((Address & 0x7F) == 8 || (Address & 0x7F) == 0x18);
        return (Address & 0x7F) == 8 ? mStatus[Apid] : mResult[Apid];
    }
    if (Address == 0x18220000U) { return mVersion << 16; }
    CHECK(Address >= TCS && Address < TCS + 9 * 672);
    return (Address >= TCS && Address < TCS + 9 * 672) ? mTcs[(Address - TCS) / 4] : 0;
}

static void PmicCommand(unsigned int Apid, unsigned int Command)
{
    unsigned int Register = (Command >> 4) & 0xFF;
    const RAIL  *Rail = &mRails[Apid - 10];

    CHECK((Command >> 27) == 1 && (Command & 0x07FFF00FU) == 0);   // a read of one byte, never a write
    CHECK(Apid >= 10 && Apid < 10 + COUNT(mRails));
    mReads++;
    mStatus[Apid] = mDeadPmic ? 0 : mPmicError ? 3 : 1;
    switch (Register) {
    case 0x04: mResult[Apid] = 0x1C; break;
    case 0x40: mResult[Apid] = Rail->Millivolt & 0xFF; break;
    case 0x41: mResult[Apid] = Rail->Millivolt >> 8; break;
    case 0x46: mResult[Apid] = Rail->On ? 0x80 : 0; break;
    default: mResult[Apid] = Register;
    }
}

static void Trigger(unsigned int Tcs)
{
    unsigned int *Base = &mTcs[Tcs * 672 / 4];
    unsigned int  Resource = Base[(mFirst + 4) / 4];
    unsigned int  Data = Base[(mFirst + 8) / 4];
    unsigned int  I;

    CHECK(Tcs < 2 && Tcs != mBusy - 1);
    CHECK(Base[mFirst / 4] == 0x10108 && Base[(mVersion == 3 ? 0x2C : 0x1C) / 4] == 1);
    if (mDeadRpmh) {
        return;
    }
    mVotes++;
    for (I = 0; I < COUNT(mRails); I++) {
        if (Resource == mRails[I].Resource) {
            CHECK(Data == (I == 2 ? 1900 : I == 3 ? 1350 : mNormal[I].Millivolt));
            mRails[I].Millivolt = Data;
            mVoltageFirst[I] = 1;
            break;
        }
        if (Resource == mRails[I].Resource + 4) {
            CHECK(Data == 1 && mVoltageFirst[I]);
            mRails[I].On = 1;
            break;
        }
    }
    CHECK(I < COUNT(mRails));
    mTcs[1] |= 1U << Tcs;
}

void PowerWrite(unsigned int Address, unsigned int Value)
{
    unsigned int Offset;
    unsigned int Control = mVersion == 3 ? 0x24 : 0x14;

    if (Address >= 0x0E600000U && Address < 0x0E600000U + APIDS * 0x80) {
        CHECK((Address & 0x7F) == 0);
        PmicCommand((Address - 0x0E600000U) / 0x80, Value);
        return;
    }
    CHECK(Address >= TCS && Address < TCS + 2 * 672);   // only the two mailboxes for immediate requests
    Offset = Address - TCS;
    if (Offset == 8) {
        mTcs[1] &= ~Value;
        return;
    }
    mTcs[Offset / 4] = Value;
    if (Offset % 672 == Control && (Value & 0x01000000U) != 0) {
        CHECK(Value == 0x01010000U);
        Trigger(Offset / 672);
    }
}

void PowerDelayUs(unsigned int Us) { mUs += Us; }

void PowerLog(const char *Name, unsigned int Number, const unsigned int *Values, unsigned int Count)
{
    size_t       Length = strlen(mLog);
    unsigned int I;

    mLines++;
    Length += (size_t)snprintf(mLog + Length, sizeof(mLog) - Length, "%s %x:", Name, Number);
    for (I = 0; I < Count; I++) {
        Length += (size_t)snprintf(mLog + Length, sizeof(mLog) - Length, " %02x", Values[I]);
    }
    snprintf(mLog + Length, sizeof(mLog) - Length, "\n");
}

static void Reset(void)
{
    memcpy(mRails, mNormal, sizeof(mRails));
    memset(mTcs, 0, sizeof(mTcs)); memset(mStatus, 0, sizeof(mStatus)); memset(mResult, 0, sizeof(mResult));
    memset(mVoltageFirst, 0, sizeof(mVoltageFirst));
    mLog[0] = 0; mBusy = mLines = mReads = mVotes = mUs = 0; mDeadPmic = mDeadRpmh = mPmicError = 0; mBrokenApid = -1;
    mVersion = 2; mStride = 20; mFirst = 0x30;
}

static int Has(const char *Text) { return strstr(mLog, Text) != NULL; }

static void TestDump(void)
{
    mTcs[(3 * 672 + 0x30 + mStride + 4) / 4] = 0x40200;   // a request for deep sleep
    PowerDump();
    CHECK(mVotes == 0 && mReads == COUNT(mRails) * 11);
    CHECK(Has("gcc 6b004: 1234\n") && Has("pin 14: 02 02\n") && Has("tcs 8: 00 00\n") && Has("  cmd 1: 40200 00\n"));
    CHECK(Has("pm8150 s 6: 1c 05 08 09 0a 0b b6 03 44 45 80\n") && Has("pm8150l s 8:") && Has("pm8150 l 9:"));
}
static void TestAllFine(void) { CHECK(PowerCountLowRails() == 0 && PowerRestoreLowRails() == 0 && mVotes == 0); }
static void TestRestore(void)
{
    mRails[0].Millivolt = 600; mRails[3].On = 0;
    CHECK(PowerCountLowRails() == 2 && Has("low supply 40200: 3b6\n") && Has("low supply 40400: 546\n"));
    CHECK(PowerRestoreLowRails() == 2 && mVotes == 4 && mUs >= 5000);
    CHECK(PowerCountLowRails() == 0 && mRails[0].Millivolt == 950 && mRails[3].On == 1);
    CHECK((mTcs[1] & 3) == 0 && mTcs[0x1C / 4] == 0 && (mTcs[0x14 / 4] & 0x01010000U) == 0);   // mailbox left clean
}
static void TestNewLayout(void)
{
    mVersion = 3; mStride = 24; mFirst = 0x34; mRails[1].On = 0;
    CHECK(PowerRestoreLowRails() == 1 && mVotes == 2 && mRails[1].On == 1);
}
static void TestFirstMailboxBusy(void)
{
    mBusy = 1; mTcs[0x1C / 4] = 1; mRails[0].On = 0;
    CHECK(PowerRestoreLowRails() == 1 && mTcs[0x1C / 4] == 1);
}
static void TestBothMailboxesBusy(void)
{
    mTcs[0x1C / 4] = 1; mTcs[(672 + 0x14) / 4] = 0x01000000U; mRails[0].On = 0;
    CHECK(PowerRestoreLowRails() == 0 && mVotes == 0);
}
static void TestUnknownController(void)
{
    mVersion = 0; mRails[0].On = 0;
    CHECK(PowerRestoreLowRails() == 0 && mVotes == 0);
    PowerDump();
    CHECK(Has("no rsc 0:\n"));
}
static void TestDeadPmic(void)
{
    mDeadPmic = 1; mRails[0].On = 0;
    CHECK(PowerCountLowRails() == 0 && PowerRestoreLowRails() == 0 && mVotes == 0);
    PowerDump();
    CHECK(Has("pm8150 s 6: ffff ffff"));
}
static void TestPmicError(void)
{
    mPmicError = 1; mRails[0].On = 0;
    CHECK(PowerCountLowRails() == 0 && PowerRestoreLowRails() == 0 && mVotes == 0);
}
static void TestMissingRail(void) { mBrokenApid = 10; mRails[0].On = 0; CHECK(PowerCountLowRails() == 0); }
static void TestDeadPowerController(void) { mDeadRpmh = 1; mRails[0].On = 0; CHECK(PowerRestoreLowRails() == 0); }

int main(void)
{
    static void (*const Tests[])(void) = {
        TestDump, TestAllFine, TestRestore, TestNewLayout, TestFirstMailboxBusy, TestBothMailboxesBusy,
        TestUnknownController, TestDeadPmic, TestPmicError, TestMissingRail, TestDeadPowerController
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
