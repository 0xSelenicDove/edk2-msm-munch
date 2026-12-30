/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* buttoncore - read the volume keys through the PMIC arbiter; no hardware access of its own. */
#pragma once

#include "../munchaudio/types.h"

#define ARB_CORE_BASE        0x0C440000U
#define ARB_CORE_SIZE        0x1100U
#define ARB_OBSERVER_BASE    0x0E600000U
#define ARB_OBSERVER_SIZE    0x00010000U        // 512 channels
#define ARB_NO_CHANNEL       0xFFFFFFFFU

#define BUTTON_VOLUME_UP     0x01U              // also the bits of the HID report
#define BUTTON_VOLUME_DOWN   0x02U

typedef struct {
    void *Context;
    uint32_t (*Read)(void *Context, uint32_t Address);
    void (*Write)(void *Context, uint32_t Address, uint32_t Value);
    void (*Wait)(void *Context);                // about a microsecond
} BUTTON_IO;

typedef struct {
    uint32_t PowerOn;                           // channel of the power-on block: volume down
    uint32_t Gpio6;                             // channel of PMIC GPIO 6: volume up
    uint8_t  Last;
    uint8_t  Pressed;
} BUTTONS;

// False if this is not the PMIC arbiter that we know, or a key has no channel.
bool ButtonsFind(BUTTONS *Buttons, const BUTTON_IO *Io);

// Call every 20 ms.  True if Pressed changed: a key counts after two equal samples.
bool ButtonsPoll(BUTTONS *Buttons, const BUTTON_IO *Io);

// Nothing pressed.  True if that is a change.
bool ButtonsReset(BUTTONS *Buttons);
