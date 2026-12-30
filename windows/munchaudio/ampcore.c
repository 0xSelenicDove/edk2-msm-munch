/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* ampcore - see ampcore.h */
#include "ampcore.h"

#define STRETCH_LIMIT  400U             // pauses to wait for a chip that holds the clock

static bool ClockHigh(const AMP_PINS *Pins)
{
    uint32_t I;

    Pins->SetClock(Pins->Context, true);
    for (I = 0; I < STRETCH_LIMIT; I++) {
        Pins->Pause(Pins->Context);
        if (Pins->Clock(Pins->Context)) {
            return true;
        }
    }
    return false;
}

static void ClockLow(const AMP_PINS *Pins)
{
    Pins->SetClock(Pins->Context, false);
    Pins->Pause(Pins->Context);
}

// Also works as a repeated start: the clock is low or released on entry.
static bool Start(const AMP_PINS *Pins)
{
    Pins->SetData(Pins->Context, true);
    Pins->Pause(Pins->Context);
    if (!ClockHigh(Pins) || !Pins->Data(Pins->Context)) {
        return false;
    }
    Pins->SetData(Pins->Context, false);
    Pins->Pause(Pins->Context);
    ClockLow(Pins);
    return true;
}

static void Stop(const AMP_PINS *Pins)
{
    Pins->SetData(Pins->Context, false);
    Pins->Pause(Pins->Context);
    (void)ClockHigh(Pins);
    Pins->SetData(Pins->Context, true);
    Pins->Pause(Pins->Context);
}

// Put one bit on the bus and return what the bus shows: a released line can be pulled low by the chip.
static bool Bit(const AMP_PINS *Pins, bool Value, bool *Stuck)
{
    bool Seen;

    Pins->SetData(Pins->Context, Value);
    Pins->Pause(Pins->Context);
    if (!ClockHigh(Pins)) {
        *Stuck = true;
    }
    Seen = Pins->Data(Pins->Context);
    ClockLow(Pins);
    return Seen;
}

static AMP_RESULT WriteByte(const AMP_PINS *Pins, uint8_t Value)
{
    bool Stuck = false;
    bool Refused;
    int  I;

    for (I = 7; I >= 0; I--) {
        (void)Bit(Pins, ((Value >> I) & 1) != 0, &Stuck);
    }
    Refused = Bit(Pins, true, &Stuck);
    if (Stuck) {
        return AMP_BUS_STUCK;
    }
    return Refused ? AMP_NO_ANSWER : AMP_OK;
}

static uint8_t ReadByte(const AMP_PINS *Pins, bool Last, bool *Stuck)
{
    uint8_t Value = 0;
    int     I;

    for (I = 0; I < 8; I++) {
        Value = (uint8_t)((Value << 1) | (Bit(Pins, true, Stuck) ? 1 : 0));
    }
    (void)Bit(Pins, Last, Stuck);
    return Value;
}

AMP_RESULT AmpRead(const AMP_PINS *Pins, uint8_t Address, uint8_t Register, uint16_t *Value)
{
    AMP_RESULT Result;
    bool       Stuck = false;
    uint8_t    High;
    uint8_t    Low;

    *Value = 0;
    if (!Start(Pins)) {
        Stop(Pins);
        return AMP_BUS_STUCK;
    }
    Result = WriteByte(Pins, (uint8_t)(Address << 1));
    if (Result == AMP_OK) {
        Result = WriteByte(Pins, Register);
    }
    if (Result == AMP_OK && !Start(Pins)) {
        Result = AMP_BUS_STUCK;
    }
    if (Result == AMP_OK) {
        Result = WriteByte(Pins, (uint8_t)((Address << 1) | 1));
    }
    if (Result == AMP_OK) {
        High = ReadByte(Pins, false, &Stuck);
        Low = ReadByte(Pins, true, &Stuck);
        if (Stuck) {
            Result = AMP_BUS_STUCK;
        } else {
            *Value = (uint16_t)((High << 8) | Low);
        }
    }
    Stop(Pins);
    return Result;
}

AMP_RESULT AmpWrite(const AMP_PINS *Pins, uint8_t Address, uint8_t Register, uint16_t Value)
{
    const uint8_t Bytes[] = { (uint8_t)(Address << 1), Register, (uint8_t)(Value >> 8), (uint8_t)Value };
    AMP_RESULT    Result = Start(Pins) ? AMP_OK : AMP_BUS_STUCK;
    uint32_t      I;

    for (I = 0; I < sizeof(Bytes) && Result == AMP_OK; I++) {
        Result = WriteByte(Pins, Bytes[I]);
    }
    Stop(Pins);
    return Result;
}
