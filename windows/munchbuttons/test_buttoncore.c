/* Host test of buttoncore.c with a simulated PMIC arbiter */
#include <assert.h>
#include <stdio.h>
#include "buttoncore.h"

#define CHANNEL_POWER  7U
#define CHANNEL_GPIO   300U

static uint32_t mVersion = 0x50000000U;
static uint32_t mPowerOn;
static uint32_t mGpio = 1;
static uint32_t mBusy;                          // answers "not yet" this often
static uint32_t mStatus = 1;
static uint32_t mCommand[512];
static uint32_t mWaits;

static uint32_t Read(void *Context, uint32_t Address)
{
    uint32_t Channel = (Address - ARB_OBSERVER_BASE) / 0x80U;

    (void)Context;
    if (Address == ARB_CORE_BASE) return mVersion;
    if (Address == ARB_CORE_BASE + 4) return 400;
    if (Address >= ARB_CORE_BASE && Address < ARB_CORE_BASE + ARB_CORE_SIZE) {
        uint32_t I = (Address - ARB_CORE_BASE - 0x900U) / 4U;

        return I == CHANNEL_POWER ? 0x01000805U : I == CHANNEL_GPIO ? 0x0100C503U : I == 3 ? 0 : 0x01020800U;
    }
    assert(Channel == CHANNEL_POWER || Channel == CHANNEL_GPIO);
    if (Address % 0x80U == 0x08U) {
        if (mBusy != 0) { mBusy--; return 0; }
        return mStatus;
    }
    assert(Address % 0x80U == 0x18U);
    assert(mCommand[Channel] == (Channel == CHANNEL_POWER ? 0x08000100U : 0x08000080U));
    return Channel == CHANNEL_POWER ? mPowerOn : mGpio;
}

static void Write(void *Context, uint32_t Address, uint32_t Value)
{
    (void)Context;
    assert(Address >= ARB_OBSERVER_BASE && Address % 0x80U == 0);       // only commands to read
    assert(Value >> 27 == 1);
    mCommand[(Address - ARB_OBSERVER_BASE) / 0x80U] = Value;
}

static void Wait(void *Context)
{
    (void)Context;
    mWaits++;
}

static const BUTTON_IO mIo = { NULL, Read, Write, Wait };

int main(void)
{
    BUTTONS Buttons;

    mVersion = 0x30000000U;
    assert(!ButtonsFind(&Buttons, &mIo));
    mVersion = 0x50000000U;
    assert(ButtonsFind(&Buttons, &mIo) && Buttons.PowerOn == CHANNEL_POWER && Buttons.Gpio6 == CHANNEL_GPIO);

    assert(!ButtonsPoll(&Buttons, &mIo) && !ButtonsPoll(&Buttons, &mIo));
    mGpio = 0;                                                          // press: second sample counts
    assert(!ButtonsPoll(&Buttons, &mIo) && ButtonsPoll(&Buttons, &mIo) && Buttons.Pressed == BUTTON_VOLUME_UP);
    assert(!ButtonsPoll(&Buttons, &mIo));                               // held: reported once
    mPowerOn = 3;                                                       // volume down and power, volume up still held
    assert(!ButtonsPoll(&Buttons, &mIo) && ButtonsPoll(&Buttons, &mIo) && Buttons.Pressed == 3);
    mPowerOn = 1;                                                       // the power key alone is not ours
    mGpio = 1;
    assert(!ButtonsPoll(&Buttons, &mIo) && ButtonsPoll(&Buttons, &mIo) && Buttons.Pressed == 0);
    mGpio = 0;                                                          // a bounce does not count
    assert(!ButtonsPoll(&Buttons, &mIo));
    mGpio = 1;
    assert(!ButtonsPoll(&Buttons, &mIo) && !ButtonsPoll(&Buttons, &mIo) && Buttons.Pressed == 0);

    mPowerOn = 2;
    mBusy = 50;                                                         // slow answer
    assert(!ButtonsPoll(&Buttons, &mIo) && ButtonsPoll(&Buttons, &mIo) && Buttons.Pressed == BUTTON_VOLUME_DOWN);
    mPowerOn = 0;
    mStatus = 3;                                                        // failed: the state stays
    assert(!ButtonsPoll(&Buttons, &mIo) && !ButtonsPoll(&Buttons, &mIo) && Buttons.Pressed == BUTTON_VOLUME_DOWN);
    mStatus = 0;                                                        // no answer: gives up in time
    mWaits = 0;
    assert(!ButtonsPoll(&Buttons, &mIo) && mWaits == 200);
    assert(ButtonsReset(&Buttons) && Buttons.Pressed == 0 && !ButtonsReset(&Buttons));
    puts("buttoncore: ok");
    return 0;
}
