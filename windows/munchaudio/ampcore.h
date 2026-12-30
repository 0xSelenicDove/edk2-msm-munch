/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* ampcore - read and write registers of the speaker amps (TFA9874) over I2C made from two plain pins. */
#pragma once

#include "types.h"

#define AMP_TOP        0x34U
#define AMP_BOTTOM     0x35U
#define AMP_REVISION   0x03U
#define AMP_TFA9874    0x74U            // low byte of the revision

typedef struct {
    void *Context;
    void (*SetClock)(void *Context, bool Released);     // false: pull low, true: let the pull-up raise it
    void (*SetData)(void *Context, bool Released);
    bool (*Clock)(void *Context);
    bool (*Data)(void *Context);
    void (*Pause)(void *Context);                       // a quarter of a bit
} AMP_PINS;

typedef enum { AMP_OK, AMP_NO_ANSWER, AMP_BUS_STUCK } AMP_RESULT;

AMP_RESULT AmpRead(const AMP_PINS *Pins, uint8_t Address, uint8_t Register, uint16_t *Value);
AMP_RESULT AmpWrite(const AMP_PINS *Pins, uint8_t Address, uint8_t Register, uint16_t Value);
