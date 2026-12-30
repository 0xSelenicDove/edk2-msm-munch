/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* tunecore - see tunecore.h */
#include "tunecore.h"

#define SAMPLE_RATE     48000U
#define FADE_FRAMES     480U                    // 10 ms, so that notes do not click
#define FULL_TURN       65536U
#define QUARTER_TURN    16384U
#define STEP_BITS       8U                      // the table has one value per 256 steps of a turn
#define SINE_ONE        32767

typedef struct {
    uint32_t LeftHz;
    uint32_t RightHz;
} NOTE;

static const NOTE mNotes[TUNE_NOTES] = {
    { 1047, 0 }, { 1319, 0 }, { 1568, 0 }, { 0, 1047 }, { 0, 1319 }, { 0, 1568 }, { 1047, 1568 },
};

static const int16_t mQuarterSine[65] = {
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739, 9512,
    10278, 11039, 11793, 12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868,
    19519, 20159, 20787, 21403, 22005, 22594, 23170, 23731, 24279, 24811, 25329, 25832, 26319,
    26790, 27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956, 30273, 30571, 30852, 31113,
    31356, 31580, 31785, 31971, 32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757, 32767
};

static int32_t RisingSine(uint32_t Angle)
{
    uint32_t Index = Angle >> STEP_BITS;
    int32_t  Rest = (int32_t)(Angle & ((1U << STEP_BITS) - 1U));

    if (Index >= 64U) {
        return mQuarterSine[64];
    }
    return mQuarterSine[Index] + (mQuarterSine[Index + 1U] - mQuarterSine[Index]) * Rest / (1 << STEP_BITS);
}

static int32_t Sine(uint32_t Angle)
{
    uint32_t InHalf = Angle % (2U * QUARTER_TURN);
    int32_t  Value = RisingSine(InHalf <= QUARTER_TURN ? InHalf : 2U * QUARTER_TURN - InHalf);

    return Angle < 2U * QUARTER_TURN ? Value : -Value;
}

static int32_t Volume(uint32_t Frame)
{
    uint32_t ToEnd = TUNE_NOTE_FRAMES - 1U - Frame;
    uint32_t Edge = Frame < ToEnd ? Frame : ToEnd;

    return Edge >= FADE_FRAMES ? TUNE_PEAK : (int32_t)(Edge * TUNE_PEAK / FADE_FRAMES);
}

static int16_t Sample(uint32_t Hz, uint32_t Frame)
{
    uint32_t Angle = (uint32_t)((uint64_t)Hz * Frame * FULL_TURN / SAMPLE_RATE % FULL_TURN);

    return (int16_t)(Sine(Angle) * Volume(Frame) / SINE_ONE);
}

uint32_t TuneFill(int16_t *Samples, uint32_t Count, uint32_t Position)
{
    uint32_t Valid = 0;
    uint32_t I;

    for (I = 0; I < Count; I++) {
        NOTE     Note = { 0, 0 };
        uint32_t Frame = 0;

        if (Position < TUNE_FRAMES && I < TUNE_FRAMES - Position) {
            Note = mNotes[(Position + I) / TUNE_NOTE_FRAMES];
            Frame = (Position + I) % TUNE_NOTE_FRAMES;
            Valid++;
        }
        Samples[2U * I] = Sample(Note.LeftHz, Frame);
        Samples[2U * I + 1U] = Sample(Note.RightHz, Frame);
    }
    return Valid;
}
