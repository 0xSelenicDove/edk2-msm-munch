/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * microphone - see microphone.h
 *
 * Power and clocks: audio processor -> VA macro (sample clock) -> TX macro -> SoundWire master -> chip.
 * Sound: microphone -> chip (ADC1) -> SoundWire -> TX macro (decimator 0) -> audio processor.
 * Registers and order of the steps: Linux lpass-va-macro.c, lpass-tx-macro.c, soundwire/qcom.c.
 * The macros' registers may only be touched while the audio processor gives them power and clocks.
 */
#include "microphone.h"
#include "adsp.h"
#include "afecore.h"
#include "micchip.h"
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
// Decimator 0: the chip's samples of one bit become 48 kHz, 16 bit.
#define TX_CHIP_CLOCK0    0xD0U
#define TX_CHIP_CLOCK1    0xD4U
#define TX_SOURCE         0x100U
#define SOURCE_MASK       0xFU
#define SOURCE_ADC1       1U
#define TX_SOURCE_KIND    0x104U
#define SOURCE_FROM_BUS   1U
#define TX_PATH           0x400U
#define PATH_RATE         0xFU
#define PATH_48_KHZ       4U
#define PATH_MUTE         (1U << 4)
#define PATH_CLOCK        (1U << 5)
#define TX_PATH_FILTER    0x404U                // high-pass filter: bits 6:5, 0 is 4 Hz, 2 is 150 Hz
#define FILTER_MASK       (3U << 5)
#define FILTER_150_HZ     (2U << 5)
#define TX_PATH_VOLUME    0x40CU                // 0 dB is 0
#define TX_FILTER_GATE    0x418U
#define GATE_MASK         3U
#define GATE_CHANGE       2U
#define GATE_OPEN         1U
#define TX_PATH_LAST      0x42CU
#define FILTER_START_MS   6U
#define SETTLE_MS         300U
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
static bool            mSwitchedOn;             // macros and pins
static bool            mPortOn;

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

static void Release(volatile UCHAR **Registers, SIZE_T Size)
{
    Unmap(*Registers, Size);
    *Registers = NULL;
}

static void UnmapAll(void)
{
    Release(&mTx, PAGE);
    Release(&mVa, PAGE);
    Release(&mBus, SWR_REGISTERS);
    Release(&mPins, BUS_PINS * PAGE);
    Release(&mReset, PAGE);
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

// The reset also switches everything in the chip off.
static void PinsOff(void)
{
    ULONG I;

    RegWrite(mReset, PIN_OUTPUT, 0);
    SleepMs(1);
    RegWrite(mReset, PIN_OUTPUT, mOldResetOutput);
    RegWrite(mReset, PIN_CONFIG, mOldResetConfig);
    for (I = 0; I < BUS_PINS; I++) {
        RegWrite(mPins, I * PAGE, mOldPins[I]);
    }
}

static bool StartBus(SWR_BUS *Bus)
{
    uint32_t Version = 0;
    bool     Ok;

    Change(mTx, TX_BUS_CLOCK, BUS_RESET, BUS_RESET);
    Change(mTx, TX_BUS_CLOCK, BUS_CLOCK_ON, BUS_CLOCK_ON);
    Change(mTx, TX_BUS_CLOCK, BUS_RESET, 0);
    Ok = SwrStart(Bus, &mBusIo, &Version);
    LogF("result: mic bus %s, version 0x%08x", Ok ? "STARTED" : "NOT STARTED", Version);
    return Ok;
}

// The chip's number on the bus, 0 if it is missing.
static uint32_t FindChip(SWR_BUS *Bus)
{
    uint32_t Chip = SwrFind(Bus, SWR_WCD938X_TX);
    ULONG    I;
    uint8_t  Id[CHIP_ID_COUNT] = { 0 };
    bool     Ok = true;

    if (Chip == 0) {
        LogF("result: mic chip NOT FOUND");
        return 0;
    }
    for (I = 0; I < CHIP_ID_COUNT; I++) {
        Ok = SwrReadChip(Bus, Chip, (uint16_t)(CHIP_ID + I), &Id[I]) && Ok;
    }
    LogF("result: mic chip FOUND as number %u, its registers %s, id %02x %02x %02x %02x", Chip,
         Ok ? "ANSWER" : "DO NOT ANSWER", Id[0], Id[1], Id[2], Id[3]);
    return Ok ? Chip : 0;
}

static bool ChipOn(void)
{
    SWR_BUS  Bus;
    uint32_t Chip;
    bool     Ok;

    if (!StartBus(&Bus)) {
        return false;
    }
    Chip = FindChip(&Bus);
    if (Chip == 0) {
        return false;
    }
    Ok = MicChipOn(&Bus, Chip);
    LogF("result: mic chip %s", Ok ? "ON" : "DID NOT SWITCH ON");
    if (!Ok) {
        return false;
    }
    Ok = SwrConnectMic(&Bus, Chip);
    LogF("result: mic %s to the bus, port 0x%08x", Ok ? "CONNECTED" : "NOT CONNECTED", RegRead(mBus, SWR_MIC_PORT));
    return Ok;
}

// Muted until PathOpen.
static void PathOn(void)
{
    RegWrite(mTx, TX_CHIP_CLOCK0, 0);
    RegWrite(mTx, TX_CHIP_CLOCK1, 0);
    Change(mTx, TX_PATH_LAST, 0x3FU, 0x0AU);
    Change(mTx, TX_SOURCE, SOURCE_MASK, SOURCE_ADC1);
    Change(mTx, TX_SOURCE_KIND, SOURCE_FROM_BUS, SOURCE_FROM_BUS);
    Change(mTx, TX_PATH, PATH_RATE | PATH_MUTE, PATH_48_KHZ | PATH_MUTE);
    Change(mTx, TX_PATH, PATH_CLOCK, PATH_CLOCK);
    Change(mTx, TX_PATH_FILTER, FILTER_MASK, FILTER_150_HZ);
    Change(mTx, TX_FILTER_GATE, GATE_MASK, GATE_CHANGE);
    Change(mTx, TX_FILTER_GATE, GATE_MASK, GATE_OPEN);
    SleepMs(FILTER_START_MS);
    RegWrite(mTx, TX_PATH_VOLUME, 0);
}

// The fast filter has removed the offset; now down to 4 Hz.
static void PathOpen(void)
{
    SleepMs(SETTLE_MS);
    Change(mTx, TX_PATH_FILTER, FILTER_MASK, 0);
    Change(mTx, TX_FILTER_GATE, GATE_MASK, GATE_CHANGE);
    SleepMs(1);
    Change(mTx, TX_FILTER_GATE, GATE_MASK, GATE_OPEN);
    Change(mTx, TX_PATH, PATH_MUTE, 0);
    LogF("mic: path 0x%x 0x%x, source 0x%x 0x%x", RegRead(mTx, TX_PATH), RegRead(mTx, TX_PATH_FILTER),
         RegRead(mTx, TX_SOURCE), RegRead(mTx, TX_SOURCE_KIND));
}

static void PathOff(void)
{
    Change(mTx, TX_PATH, PATH_MUTE, PATH_MUTE);
    Change(mTx, TX_PATH, PATH_CLOCK, 0);
    Change(mTx, TX_PATH, PATH_MUTE, 0);
}

bool MicrophoneOpen(void)
{
    if (!GetPower()) {
        LogF("result: mic NO POWER, registers not touched");
        return false;
    }
    if (!Map()) {
        LogF("result: mic registers cannot be mapped");
        return false;
    }
    mSwitchedOn = true;
    MacrosOn();
    PinsOn();
    if (!ChipOn()) {
        return false;
    }
    PathOn();
    mPortOn = AdspRequest("mic format", AfeMicFormat(), 0, NULL) && AdspRequest("mic port", AfeMicPort(true), 0, NULL);
    if (mPortOn) {
        PathOpen();
    }
    return mPortOn;
}

void MicrophoneClose(void)
{
    if (mPortOn) {
        (void)AdspRequest("mic port stop", AfeMicPort(false), 0, NULL);
        mPortOn = false;
    }
    if (mSwitchedOn) {
        PathOff();
        PinsOff();
        MacrosOff();
        mSwitchedOn = false;
    }
    UnmapAll();
    ReturnPower();
}
