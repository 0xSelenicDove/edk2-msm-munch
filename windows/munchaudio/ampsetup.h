/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * ampsetup - switch a speaker amp (TFA9874) on and off for a quiet test.
 *
 * There is no speaker protection yet, so the voltage booster always stays off and the gain is far below the default.
 * Every step reads back what it wrote and stops if the chip shows something else.
 */
#pragma once

#include "types.h"

#define AMP_GAIN_TEST    45U            // the default is 182, the most this code accepts is AMP_GAIN_LIMIT
#define AMP_GAIN_LIMIT   64U

typedef struct {
    void *Context;
    bool (*Read)(void *Context, uint8_t Register, uint16_t *Value);
    bool (*Write)(void *Context, uint8_t Register, uint16_t Value);
    void (*PauseMs)(void *Context, uint32_t Ms);
} AMP_IO;

typedef struct {
    uint16_t Control;                   // register 0
    uint16_t Alarms;                    // register 0x10
    uint16_t State;                     // register 0x11
} AMP_STATUS;

// Reset, then set up for one slot of a 48 kHz stream with two 16-bit slots.  The amp stays off.
bool AmpConfigure(const AMP_IO *Io, uint8_t Slot, uint32_t Gain);
// The stream's clock must be running.  On failure the amp is off again.
bool AmpPowerUp(const AMP_IO *Io, AMP_STATUS *Status);
bool AmpPowerDown(const AMP_IO *Io);
// False if it cannot be read, if the booster is on or if the chip reports a fault.
bool AmpIsHealthy(const AMP_IO *Io, AMP_STATUS *Status);
