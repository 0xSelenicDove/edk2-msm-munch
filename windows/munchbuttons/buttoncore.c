/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* buttoncore - see buttoncore.h.  Registers: PMIC arbiter v5, as in Linux spmi-pmic-arb.c and our MunchButtonsDxe. */
#include "buttoncore.h"

#define CORE_VERSION         (ARB_CORE_BASE + 0x0000U)
#define CORE_FEATURES        (ARB_CORE_BASE + 0x0004U)
#define CORE_CHANNEL(I)      (ARB_CORE_BASE + 0x0900U + 4U * (I))
#define KNOWN_VERSION        5U
#define MAX_CHANNELS         512U

#define OBSERVER(Channel)    (ARB_OBSERVER_BASE + 0x80U * (Channel))
#define AT_COMMAND           0x00U
#define AT_STATUS            0x08U
#define AT_DATA              0x18U
#define READ_ONE_BYTE        (1U << 27)
#define STATUS_DONE          0x01U
#define STATUS_FAILED        0x0EU
#define MAX_WAITS            200U

// Block = PMIC number << 8 | register address >> 8.  Both keys hang on PMIC 0, the PM8150.
#define BLOCK_POWER_ON       0x008U
#define BLOCK_GPIO6          0x0C5U
#define POWER_ON_STATUS      0x10U
#define POWER_ON_VOLUME_DOWN 0x02U
#define GPIO_STATUS          0x08U
#define GPIO_LEVEL           0x01U              // low while the key is pressed

static uint32_t FindChannel(const BUTTON_IO *Io, uint32_t Block)
{
    uint32_t Count = Io->Read(Io->Context, CORE_FEATURES) & 0x7FFU;
    uint32_t I;

    for (I = 0; I < Count && I < MAX_CHANNELS; I++) {
        uint32_t Map = Io->Read(Io->Context, CORE_CHANNEL(I));

        if (Map != 0 && ((Map >> 8) & 0xFFFU) == Block) {
            return I;
        }
    }
    return ARB_NO_CHANNEL;
}

bool ButtonsFind(BUTTONS *Buttons, const BUTTON_IO *Io)
{
    static const BUTTONS Nothing = { ARB_NO_CHANNEL, ARB_NO_CHANNEL, 0, 0 };

    *Buttons = Nothing;
    if (Io->Read(Io->Context, CORE_VERSION) >> 28 != KNOWN_VERSION) {
        return false;
    }
    Buttons->PowerOn = FindChannel(Io, BLOCK_POWER_ON);
    Buttons->Gpio6 = FindChannel(Io, BLOCK_GPIO6);
    return Buttons->PowerOn != ARB_NO_CHANNEL && Buttons->Gpio6 != ARB_NO_CHANNEL;
}

static bool ReadPmic(const BUTTON_IO *Io, uint32_t Channel, uint32_t Register, uint32_t *Value)
{
    uint32_t I;

    Io->Write(Io->Context, OBSERVER(Channel) + AT_COMMAND, READ_ONE_BYTE | (Register << 4));
    for (I = 0; I < MAX_WAITS; I++) {
        uint32_t Status = Io->Read(Io->Context, OBSERVER(Channel) + AT_STATUS);

        if ((Status & STATUS_DONE) != 0) {
            *Value = Io->Read(Io->Context, OBSERVER(Channel) + AT_DATA);
            return (Status & STATUS_FAILED) == 0;
        }
        Io->Wait(Io->Context);
    }
    return false;
}

bool ButtonsPoll(BUTTONS *Buttons, const BUTTON_IO *Io)
{
    uint32_t PowerOn;
    uint32_t Gpio;
    uint8_t  Now;
    bool     Changed;

    if (!ReadPmic(Io, Buttons->PowerOn, POWER_ON_STATUS, &PowerOn) ||
        !ReadPmic(Io, Buttons->Gpio6, GPIO_STATUS, &Gpio)) {
        return false;                           // keep the state, the next sample is close
    }
    Now = (uint8_t)(((Gpio & GPIO_LEVEL) == 0 ? BUTTON_VOLUME_UP : 0) |
                    ((PowerOn & POWER_ON_VOLUME_DOWN) != 0 ? BUTTON_VOLUME_DOWN : 0));
    Changed = Now == Buttons->Last && Now != Buttons->Pressed;
    Buttons->Last = Now;
    if (Changed) {
        Buttons->Pressed = Now;
    }
    return Changed;
}

bool ButtonsReset(BUTTONS *Buttons)
{
    bool Changed = Buttons->Pressed != 0;

    Buttons->Last = 0;
    Buttons->Pressed = 0;
    return Changed;
}
