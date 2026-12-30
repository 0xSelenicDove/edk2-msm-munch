/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * ampsetup - see ampsetup.h
 *
 * Register facts: NXP's tfa98xx field list and the small TFA987x drivers of the Linux ports for this chip.
 */
#include "ampsetup.h"

#define REG_CONTROL      0x00U
#define CONTROL_OFF      (1U << 0)
#define CONTROL_RESET    (1U << 1)
#define CONTROL_AMP      (1U << 3)
#define CONTROL_BOOST    (1U << 4)
#define CONTROL_KNOWN    (CONTROL_OFF | CONTROL_RESET | CONTROL_AMP | CONTROL_BOOST)
#define REG_CONTROL1     0x01U
#define CONTROL1_READY   (1U << 2)      // "configured": the chip waits for it before it starts
#define REG_ALARMS       0x10U
#define ALARMS_GOOD      0x0016U        // booster current, temperature and supply are fine
#define ALARMS_BAD       0x0068U        // too much current, manual alarm, stream error
#define REG_STATE        0x11U
#define STATE_CLOCKS     (1U << 7)
#define REG_AMP          0x52U
#define AMP_GAIN_SHIFT   5U
#define AMP_GAIN_MASK    (0xFFU << AMP_GAIN_SHIFT)

#define RESET_WAIT_MS    5U
#define MUTE_WAIT_MS     10U
#define CLOCK_WAIT_MS    100U

typedef struct {
    uint8_t  Register;
    uint16_t Mask;
    uint16_t Value;
} AMP_SETTING;

static bool Update(const AMP_IO *Io, uint8_t Register, uint16_t Mask, uint16_t Value)
{
    uint16_t Old;
    uint16_t Now;

    if (!Io->Read(Io->Context, Register, &Old) ||
        !Io->Write(Io->Context, Register, (uint16_t)((Old & ~Mask) | Value)) ||
        !Io->Read(Io->Context, Register, &Now)) {
        return false;
    }
    return (Now & Mask) == Value;
}

static bool SetControl(const AMP_IO *Io, uint16_t Value)
{
    return Update(Io, REG_CONTROL, CONTROL_KNOWN, Value);
}

bool AmpConfigure(const AMP_IO *Io, uint8_t Slot, uint32_t Gain)
{
    static const AMP_SETTING Settings[] = {
        { 0x51, 1U << 7, 0 },                               // no automatic power saving
        { 0x20, 0xF000, 0 },                                // 32 bit clocks per sample
        { 0x21, 0x01FF, 1U | (15U << 4) },                  // two slots of 16 bits
        { 0x22, 0x007C, 15U << 2 },                         // 16-bit samples
        { 0x23, 0x001B, 1 },                                // sound in, no measurements out
    };
    uint32_t I;

    if (Slot > 1 || Gain > AMP_GAIN_LIMIT || !Io->Write(Io->Context, REG_CONTROL, CONTROL_OFF | CONTROL_RESET)) {
        return false;
    }
    Io->PauseMs(Io->Context, RESET_WAIT_MS);
    if (!SetControl(Io, CONTROL_OFF)) {
        return false;
    }
    for (I = 0; I < sizeof(Settings) / sizeof(Settings[0]); I++) {
        if (!Update(Io, Settings[I].Register, Settings[I].Mask, Settings[I].Value)) {
            return false;
        }
    }
    // The second input is not used, but on the same slot as the first it makes the chip report a stream error.
    return Update(Io, 0x26, 0x00FF, (uint16_t)(Slot | ((1U - Slot) << 4))) &&
           Update(Io, REG_AMP, AMP_GAIN_MASK, (uint16_t)(Gain << AMP_GAIN_SHIFT));
}

static bool ReadStatus(const AMP_IO *Io, AMP_STATUS *Status)
{
    Status->Control = 0;
    Status->Alarms = 0;
    Status->State = 0;
    return Io->Read(Io->Context, REG_CONTROL, &Status->Control) && Io->Read(Io->Context, REG_ALARMS, &Status->Alarms) &&
           Io->Read(Io->Context, REG_STATE, &Status->State);
}

bool AmpIsHealthy(const AMP_IO *Io, AMP_STATUS *Status)
{
    return ReadStatus(Io, Status) && (Status->Control & CONTROL_BOOST) == 0 &&
           (Status->Alarms & ALARMS_GOOD) == ALARMS_GOOD && (Status->Alarms & ALARMS_BAD) == 0 &&
           (Status->State & STATE_CLOCKS) != 0;
}

static bool WaitForClocks(const AMP_IO *Io, AMP_STATUS *Status)
{
    uint32_t I;

    for (I = 0; I < CLOCK_WAIT_MS; I++) {
        if (!ReadStatus(Io, Status)) {
            return false;
        }
        if ((Status->State & STATE_CLOCKS) != 0) {
            return true;
        }
        Io->PauseMs(Io->Context, 1);
    }
    return false;
}

// The alarms remember old events until they are read: let the chip settle and drop what switching it on caused.
static bool Settle(const AMP_IO *Io, AMP_STATUS *Status)
{
    Io->PauseMs(Io->Context, MUTE_WAIT_MS);
    return ReadStatus(Io, Status);
}

static bool GainIsLow(const AMP_IO *Io)
{
    uint16_t Value;

    return Io->Read(Io->Context, REG_AMP, &Value) && ((Value & AMP_GAIN_MASK) >> AMP_GAIN_SHIFT) <= AMP_GAIN_LIMIT;
}

bool AmpPowerUp(const AMP_IO *Io, AMP_STATUS *Status)
{
    if (GainIsLow(Io) && Update(Io, REG_CONTROL1, CONTROL1_READY, CONTROL1_READY) && SetControl(Io, 0) &&
        WaitForClocks(Io, Status) && Settle(Io, Status) && AmpIsHealthy(Io, Status) &&
        SetControl(Io, CONTROL_AMP)) {
        Io->PauseMs(Io->Context, MUTE_WAIT_MS);
        if (AmpIsHealthy(Io, Status)) {
            return true;
        }
    }
    (void)AmpPowerDown(Io);
    return false;
}

bool AmpPowerDown(const AMP_IO *Io)
{
    (void)SetControl(Io, 0);
    Io->PauseMs(Io->Context, MUTE_WAIT_MS);
    return SetControl(Io, CONTROL_OFF);
}
