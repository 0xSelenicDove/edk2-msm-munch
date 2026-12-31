/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* playcore - see playcore.h */
#include "playcore.h"

#define OCTAVES_PER_DB   10885                  // log2(10) / 20, in 1/65536
#define TABLE_BITS       12U                    // 16 steps per octave
#define GAIN_BITS        15U
#define RAMP_STEP        69                     // PLAY_FULL in 10 ms
#define TICKS_PER_SECOND 10000000ULL
#define SAMPLE_BYTES     2U

// 2^(-I / 16)
static const int32_t mOctave[17] = {
    32768, 31379, 30048, 28774, 27554, 26386, 25268, 24196, 23170,
    22188, 21247, 20347, 19484, 18658, 17867, 17109, 16384
};

uint32_t PlayFrameBytes(const PLAY_FORMAT *Format)
{
    return Format->Channels * SAMPLE_BYTES;
}

int32_t PlayGain(int32_t Decibels)
{
    uint32_t Octaves;
    uint32_t Index;
    int32_t  Rest;
    int32_t  Value;

    if (Decibels >= 0) {
        return PLAY_FULL;
    }
    if (Decibels <= PLAY_LOWEST_DB) {
        return 0;
    }
    Octaves = (uint32_t)((uint64_t)(uint32_t)-Decibels * OCTAVES_PER_DB / 65536U);
    Index = (Octaves & 0xFFFFU) >> TABLE_BITS;
    Rest = (int32_t)(Octaves & ((1U << TABLE_BITS) - 1U));
    Value = mOctave[Index] - (mOctave[Index] - mOctave[Index + 1U]) * Rest / (1 << TABLE_BITS);
    return Value >> (Octaves >> 16);
}

static int32_t Step(int32_t Now, int32_t Target)
{
    if (Now < Target) {
        return Target - Now > RAMP_STEP ? Now + RAMP_STEP : Target;
    }
    return Now - Target > RAMP_STEP ? Now - RAMP_STEP : Target;
}

uint32_t PlayCopy(int16_t *Out, uint32_t Count, const int16_t *Ring, uint32_t Size, uint32_t Offset,
                  PLAY_VOLUME *Volume, uint32_t Channels)
{
    uint32_t Frames = Size / (Channels * SAMPLE_BYTES);
    uint32_t Frame = Offset / (Channels * SAMPLE_BYTES);
    uint32_t I;
    uint32_t Channel;

    for (I = 0; I < Count; I++) {
        for (Channel = 0; Channel < Channels; Channel++) {
            Volume->Now[Channel] = Step(Volume->Now[Channel], Volume->Target[Channel]);
            Out[Channels * I + Channel] =
                (int16_t)(Ring[Channels * Frame + Channel] * Volume->Now[Channel] / (1 << GAIN_BITS));
        }
        Frame = Frame + 1U == Frames ? 0 : Frame + 1U;
    }
    return Frame * Channels * SAMPLE_BYTES;
}

uint32_t PlayStore(int16_t *Ring, uint32_t Size, uint32_t Offset, const int16_t *Mono, uint32_t Count,
                   uint32_t Channels)
{
    uint32_t Frames = Size / (Channels * SAMPLE_BYTES);
    uint32_t Frame = Offset / (Channels * SAMPLE_BYTES);
    uint32_t I;
    uint32_t Channel;

    for (I = 0; I < Count; I++) {
        for (Channel = 0; Channel < Channels; Channel++) {
            Ring[Channels * Frame + Channel] = Mono[I];
        }
        Frame = Frame + 1U == Frames ? 0 : Frame + 1U;
    }
    return Frame * Channels * SAMPLE_BYTES;
}

int32_t PlayPeak(const int16_t *Samples, uint32_t Count)
{
    int32_t  Peak = 0;
    uint32_t I;

    for (I = 0; I < Count; I++) {
        int32_t Distance = Samples[I] < 0 ? -(int32_t)Samples[I] : Samples[I];

        Peak = Distance > Peak ? Distance : Peak;
    }
    return Peak;
}

uint64_t PlayPosition(uint64_t Read, const PLAY_FORMAT *Format, uint64_t Elapsed)
{
    uint64_t FrameBytes = PlayFrameBytes(Format);
    uint64_t BlockBytes = Format->BlockFrames * FrameBytes;
    uint64_t Moved = Elapsed >= Format->BlockFrames * TICKS_PER_SECOND / Format->Rate
                         ? Format->BlockFrames
                         : Elapsed * Format->Rate / TICKS_PER_SECOND;

    if (Read < BlockBytes) {
        return 0;
    }
    return Read - BlockBytes + Moved * FrameBytes;
}
