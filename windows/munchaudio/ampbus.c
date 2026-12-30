/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* ampbus - see ampbus.h */
#include "ampbus.h"
#include "../munchuart/filelog.h"

#define TLMM_NORTH      0x0F900000ULL
#define PIN_SIZE        0x1000U
#define PIN_CONFIG      0x0U
#define PIN_IO          0x4U
#define PIN_IO_IN       (1U << 0)
#define PIN_PULL_UP     3U              // GPIO function, input, 2 mA
#define PIN_OUTPUT      (1U << 9)
#define PIN_DATA        119U
#define PIN_CLOCK       120U
#define QUARTER_BIT_US  5U              // 50 kHz

typedef struct {
    volatile UCHAR *Registers;
    ULONG           OldConfig;
    ULONG           OldIo;
} BUS_PIN;

static BUS_PIN mData;
static BUS_PIN mClock;

// The lines are only ever pulled low or released, never driven high.
static void Drive(const BUS_PIN *Pin, bool Released)
{
    RegWrite(Pin->Registers, PIN_CONFIG, PIN_PULL_UP | (Released ? 0 : PIN_OUTPUT));
}

static bool Level(const BUS_PIN *Pin)
{
    return (RegRead(Pin->Registers, PIN_IO) & PIN_IO_IN) != 0;
}

static void SetClock(void *Context, bool Released)
{
    UNREFERENCED_PARAMETER(Context);
    Drive(&mClock, Released);
}

static void SetData(void *Context, bool Released)
{
    UNREFERENCED_PARAMETER(Context);
    Drive(&mData, Released);
}

static bool Clock(void *Context)
{
    UNREFERENCED_PARAMETER(Context);
    return Level(&mClock);
}

static bool Data(void *Context)
{
    UNREFERENCED_PARAMETER(Context);
    return Level(&mData);
}

static void Pause(void *Context)
{
    UNREFERENCED_PARAMETER(Context);
    KeStallExecutionProcessor(QUARTER_BIT_US);
}

static const AMP_PINS mPins = { NULL, SetClock, SetData, Clock, Data, Pause };

static bool OpenPin(BUS_PIN *Pin, ULONG Number)
{
    Pin->Registers = MapDevice(TLMM_NORTH + (ULONG64)Number * PIN_SIZE, PIN_SIZE);
    if (Pin->Registers == NULL) {
        return false;
    }
    Pin->OldConfig = RegRead(Pin->Registers, PIN_CONFIG);
    Pin->OldIo = RegRead(Pin->Registers, PIN_IO);
    Drive(Pin, true);
    RegWrite(Pin->Registers, PIN_IO, 0);
    return true;
}

static void ClosePin(BUS_PIN *Pin)
{
    if (Pin->Registers != NULL) {
        RegWrite(Pin->Registers, PIN_IO, Pin->OldIo);
        RegWrite(Pin->Registers, PIN_CONFIG, Pin->OldConfig);
        Unmap(Pin->Registers, PIN_SIZE);
        Pin->Registers = NULL;
    }
}

bool AmpBusOpen(void)
{
    return OpenPin(&mData, PIN_DATA) && OpenPin(&mClock, PIN_CLOCK);
}

void AmpBusClose(void)
{
    ClosePin(&mData);
    ClosePin(&mClock);
}

static bool Worked(UCHAR Address, UCHAR Register, AMP_RESULT Result)
{
    if (Result != AMP_OK) {
        LogF("amp 0x%02x register 0x%02x: %s", Address, Register, Result == AMP_NO_ANSWER ? "NO ANSWER" : "BUS STUCK");
    }
    return Result == AMP_OK;
}

bool AmpBusRead(void *Context, uint8_t Register, uint16_t *Value)
{
    UCHAR Address = *(const UCHAR *)Context;

    return Worked(Address, Register, AmpRead(&mPins, Address, Register, Value));
}

bool AmpBusWrite(void *Context, uint8_t Register, uint16_t Value)
{
    UCHAR Address = *(const UCHAR *)Context;

    LogF("amp 0x%02x register 0x%02x = 0x%04x", Address, Register, Value);
    return Worked(Address, Register, AmpWrite(&mPins, Address, Register, Value));
}

void AmpBusPauseMs(void *Context, uint32_t Ms)
{
    UNREFERENCED_PARAMETER(Context);
    SleepMs(Ms);
}
