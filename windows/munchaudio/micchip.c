/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* micchip - see micchip.h.  Registers, values and order: Linux sound/soc/codecs/wcd938x.c; voltage and gain: munch */
#include "micchip.h"

#define COUNT(Array)      (sizeof(Array) / sizeof((Array)[0]))
#define MIC_2750_MV       ((2750U - 1000U) / 50U)
#define MIC_GAIN          20U                   // of 20, 30 dB

typedef struct {
    uint16_t Register;
    uint8_t  Mask;
    uint8_t  Value;
    uint8_t  PauseMs;
} STEP;

static const STEP mSteps[] = {
    // wake up, start the reference voltage
    { 0x3103, 0x0E, 0x0E, 0 },
    { 0x3103, 0x80, 0x80, 1 },
    { 0x3103, 0x40, 0x40, 1 },
    { 0x312A, 0x10, 0x00, 0 },
    { 0x3029, 0xF0, 0x80, 0 },
    { 0x3001, 0x80, 0x80, 0 },
    { 0x3001, 0x40, 0x40, 10 },
    { 0x3001, 0x40, 0x00, 0 },
    // settings of the recording side
    { 0x345B, 0x02, 0x02, 0 },
    { 0x31E1, 0xFF, 0x14, 0 },
    { 0x31DF, 0x1F, 0x08, 0 },
    { 0x34D0, 0xFF, 0x55, 0 },
    { 0x34D1, 0xFF, 0x44, 0 },
    { 0x34D2, 0xFF, 0x11, 0 },
    { 0x34D3, 0xFF, 0x00, 0 },
    { 0x34D4, 0xFF, 0x00, 0 },
    { 0x306B, 0xE0, 0xE0, 0 },
    { 0x3022, 0x3F, MIC_2750_MV, 0 },
    { 0x300E, 0x1F, MIC_GAIN, 0 },
    { 0x3405, 0xFF, 0x00, 0 },                  // bus clock 9.6 MHz
    // clocks, then the microphone's voltage
    { 0x3409, 0xF0, 0xF0, 0 },
    { 0x3408, 0x18, 0x18, 0 },
    { 0x3417, 0x01, 0x01, 0 },
    { 0x3022, 0xC0, 0x40, 10 },
    // converter: normal mode, with its high-pass filter reset meanwhile
    { 0x3457, 0x03, 0x02, 0 },
    { 0x300F, 0x40, 0x40, 0 },
    { 0x3410, 0x0F, 0x03, 0 },
    { 0x300F, 0x40, 0x00, 0 },
};

static bool Change(SWR_BUS *Bus, uint32_t Number, const STEP *Step)
{
    uint8_t Old = 0;

    if (!SwrReadChip(Bus, Number, Step->Register, &Old) ||
        !SwrWriteChip(Bus, Number, Step->Register, (uint8_t)((Old & ~Step->Mask) | Step->Value))) {
        return false;
    }
    if (Step->PauseMs != 0) {
        Bus->Io->PauseUs(Bus->Io->Context, 1000U * Step->PauseMs);
    }
    return true;
}

// Reading one of the first settings back shows that writing works at all.
static bool IsAwake(SWR_BUS *Bus, uint32_t Number)
{
    uint8_t Value = 0;

    return SwrReadChip(Bus, Number, 0x3001U, &Value) && (Value & 0xC0U) == 0x80U;
}

bool MicChipOn(SWR_BUS *Bus, uint32_t Number)
{
    uint32_t I;

    for (I = 0; I < COUNT(mSteps); I++) {
        if (!Change(Bus, Number, &mSteps[I])) {
            return false;
        }
    }
    return IsAwake(Bus, Number);
}
