/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * micprobe - see micprobe.h
 *
 * Way to the chip: audio processor (power, clocks) -> VA macro (sample clock) -> TX macro -> SoundWire master -> chip.
 * Registers and order of the steps: Linux lpass-va-macro.c, lpass-tx-macro.c, soundwire/qcom.c.
 * The macros' registers may only be touched while the audio processor gives them power and clocks.
 */
#include "micprobe.h"
#include "adsp.h"
#include "afecore.h"
#include "swrcore.h"
#include "../munchuart/filelog.h"

#define TX_MACRO          0x03220000ULL
#define VA_MACRO          0x03370000ULL
#define TX_BUS            0x03230000ULL
#define LPASS_PINS        0x033C0000ULL
#define RESET_PIN         (0x0F500000ULL + 32U * 0x1000U)       // TLMM south, pin 32
#define PAGE              0x1000U
#define PIN_CONFIG        0x0U
#define PIN_OUTPUT        0x4U
#define PIN_IS_OUTPUT     (1U << 9)
#define PIN_HIGH          2U
#define BUS_PINS          3U                    // clock and two data lines
#define MACRO_CLOCK       0x00U                 // the same places in both macros
#define MACRO_FRAME       0x04U
#define FRAME_ON          1U
#define FRAME_CLEAR       2U
#define TX_BUS_CLOCK      0x08U
#define BUS_CLOCK_ON      1U
#define BUS_RESET         2U
#define VA_TOP            0x80U
#define VA_BROADCAST      2U
#define TX_FREQUENCY      0x90U
#define CORE_HZ           19200000U
#define CHIP_ID           0x3401U
#define CHIP_ID_COUNT     4U
#define RESET_MS          20U
#define STALL_US          50U

static const ULONG mClocks[] = { AFE_CLOCK_TX_CORE, AFE_CLOCK_TX_CORE_2X, AFE_CLOCK_VA_CORE };
static const ULONG mBlocks[] = { AFE_BLOCK_MACRO, AFE_BLOCK_CODEC };
static const ULONG mBusPinConfig[BUS_PINS] = { 0x4U, 0x6U, 0x6U };      // bus function; data lines keep their level

static volatile UCHAR *mTx;
static volatile UCHAR *mVa;
static volatile UCHAR *mBus;
static volatile UCHAR *mPins;
static volatile UCHAR *mReset;
static ULONG           mHandles[ARRAYSIZE(mBlocks)];
static ULONG           mBlocksOn;
static ULONG           mClocksOn;
static ULONG           mOldPins[BUS_PINS];
static ULONG           mOldResetConfig;
static ULONG           mOldResetOutput;

static uint32_t BusRead(void *Context, uint32_t Offset)
{
    UNREFERENCED_PARAMETER(Context);
    return RegRead(mBus, Offset);
}

static void BusWrite(void *Context, uint32_t Offset, uint32_t Value)
{
    UNREFERENCED_PARAMETER(Context);
    RegWrite(mBus, Offset, Value);
}

static void BusPause(void *Context, uint32_t Us)
{
    UNREFERENCED_PARAMETER(Context);
    if (Us > STALL_US) {
        SleepMs((Us + 999U) / 1000U);
    } else {
        KeStallExecutionProcessor(Us);
    }
}

static const SWR_IO mBusIo = { NULL, BusRead, BusWrite, BusPause };

static void Change(volatile UCHAR *Base, ULONG Offset, ULONG Mask, ULONG Value)
{
    RegWrite(Base, Offset, (RegRead(Base, Offset) & ~Mask) | Value);
}

static bool GetPower(void)
{
    static APR_REPLY Reply;

    for (mBlocksOn = 0; mBlocksOn < ARRAYSIZE(mBlocks); mBlocksOn++) {
        if (!AdspRequest("mic power", AfePower(mBlocks[mBlocksOn]), AFE_POWER_GRANTED, &Reply)) {
            return false;
        }
        mHandles[mBlocksOn] = Reply.Words[0];
    }
    for (mClocksOn = 0; mClocksOn < ARRAYSIZE(mClocks); mClocksOn++) {
        if (!AdspRequest("mic clock", AfeClock(mClocks[mClocksOn], CORE_HZ, true), 0, NULL)) {
            return false;
        }
    }
    return true;
}

static void ReturnPower(void)
{
    while (mClocksOn > 0) {
        mClocksOn--;
        (void)AdspRequest("mic clock off", AfeClock(mClocks[mClocksOn], CORE_HZ, false), 0, NULL);
    }
    while (mBlocksOn > 0) {
        mBlocksOn--;
        (void)AdspRequest("mic power off", AfePowerOff(mBlocks[mBlocksOn], mHandles[mBlocksOn]), 0, NULL);
    }
}

static bool Map(void)
{
    mTx = MapDevice(TX_MACRO, PAGE);
    mVa = MapDevice(VA_MACRO, PAGE);
    mBus = MapDevice(TX_BUS, SWR_REGISTERS);
    mPins = MapDevice(LPASS_PINS, BUS_PINS * PAGE);
    mReset = MapDevice(RESET_PIN, PAGE);
    return mTx != NULL && mVa != NULL && mBus != NULL && mPins != NULL && mReset != NULL;
}

static void UnmapAll(void)
{
    Unmap(mTx, PAGE);
    Unmap(mVa, PAGE);
    Unmap(mBus, SWR_REGISTERS);
    Unmap(mPins, BUS_PINS * PAGE);
    Unmap(mReset, PAGE);
}

static void MacrosOn(void)
{
    Change(mVa, MACRO_CLOCK, 1U, 1U);
    Change(mVa, MACRO_FRAME, FRAME_ON | FRAME_CLEAR, FRAME_ON | FRAME_CLEAR);
    Change(mVa, MACRO_FRAME, FRAME_ON | FRAME_CLEAR, FRAME_ON);
    Change(mVa, VA_TOP, VA_BROADCAST, VA_BROADCAST);
    Change(mTx, TX_FREQUENCY, 1U, 1U);
    Change(mTx, MACRO_CLOCK, 1U, 1U);
    Change(mTx, MACRO_FRAME, FRAME_ON, FRAME_ON);
    LogF("mic: macros on, clock 0x%x 0x%x, frame 0x%x 0x%x", RegRead(mVa, MACRO_CLOCK), RegRead(mTx, MACRO_CLOCK),
         RegRead(mVa, MACRO_FRAME), RegRead(mTx, MACRO_FRAME));
}

static void MacrosOff(void)
{
    Change(mTx, TX_BUS_CLOCK, BUS_CLOCK_ON, 0);
    Change(mTx, MACRO_FRAME, FRAME_ON, 0);
    Change(mTx, MACRO_CLOCK, 1U, 0);
    Change(mVa, MACRO_CLOCK, 1U, 0);
    Change(mVa, MACRO_FRAME, FRAME_ON, 0);
    Change(mVa, VA_TOP, VA_BROADCAST, 0);
}

static void PinsOn(void)
{
    ULONG I;

    for (I = 0; I < BUS_PINS; I++) {
        mOldPins[I] = RegRead(mPins, I * PAGE);
        RegWrite(mPins, I * PAGE, mBusPinConfig[I]);
    }
    mOldResetConfig = RegRead(mReset, PIN_CONFIG);
    mOldResetOutput = RegRead(mReset, PIN_OUTPUT);
    LogF("mic: reset pin was 0x%x 0x%x, bus pins 0x%x 0x%x 0x%x", mOldResetConfig, mOldResetOutput, mOldPins[0],
         mOldPins[1], mOldPins[2]);
    RegWrite(mReset, PIN_OUTPUT, 0);
    RegWrite(mReset, PIN_CONFIG, PIN_IS_OUTPUT);
    SleepMs(RESET_MS);
    RegWrite(mReset, PIN_OUTPUT, PIN_HIGH);
    SleepMs(RESET_MS);
}

static void PinsOff(void)
{
    ULONG I;

    RegWrite(mReset, PIN_OUTPUT, mOldResetOutput);
    RegWrite(mReset, PIN_CONFIG, mOldResetConfig);
    for (I = 0; I < BUS_PINS; I++) {
        RegWrite(mPins, I * PAGE, mOldPins[I]);
    }
}

static void AskChip(void)
{
    SWR_BUS  Bus;
    uint32_t Version = 0;
    uint32_t Chip;
    ULONG    I;
    uint8_t  Id[CHIP_ID_COUNT] = { 0 };
    bool     Ok;

    Change(mTx, TX_BUS_CLOCK, BUS_RESET, BUS_RESET);
    Change(mTx, TX_BUS_CLOCK, BUS_CLOCK_ON, BUS_CLOCK_ON);
    Change(mTx, TX_BUS_CLOCK, BUS_RESET, 0);
    Ok = SwrStart(&Bus, &mBusIo, &Version);
    LogF("result: mic bus %s, version 0x%08x", Ok ? "STARTED" : "NOT STARTED", Version);
    if (!Ok) {
        return;
    }
    Chip = SwrFind(&Bus, SWR_WCD938X_TX);
    for (I = 1; I <= SWR_MAX_DEVICES; I++) {
        ULONG64 Address = SwrDevice(&Bus, I);

        if (Address != 0) {
            LogF("mic: chip %lu has address 0x%012llx", I, Address);
        }
    }
    if (Chip == 0) {
        LogF("result: mic chip NOT FOUND");
        return;
    }
    for (I = 0; I < CHIP_ID_COUNT; I++) {
        Ok = SwrReadChip(&Bus, Chip, (uint16_t)(CHIP_ID + I), &Id[I]) && Ok;
    }
    LogF("result: mic chip FOUND as number %u, its registers %s, id %02x %02x %02x %02x", Chip,
         Ok ? "ANSWER" : "DO NOT ANSWER", Id[0], Id[1], Id[2], Id[3]);
}

void MicProbe(void)
{
    LogF("mic test: start");
    if (GetPower()) {
        if (Map()) {
            MacrosOn();
            PinsOn();
            AskChip();
            PinsOff();
            MacrosOff();
        } else {
            LogF("result: mic registers cannot be mapped");
        }
        UnmapAll();
    } else {
        LogF("result: mic NO POWER, registers not touched");
    }
    ReturnPower();
    LogF("result: mic test FINISHED");
}
