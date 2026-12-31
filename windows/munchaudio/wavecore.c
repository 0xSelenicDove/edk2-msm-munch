/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* wavecore - see wavecore.h */
#include "wavecore.h"

#define FRAME_BYTES  2U

static void Put(uint8_t *Header, uint32_t Offset, uint32_t Value)
{
    uint32_t I;

    for (I = 0; I < 4U; I++) {
        Header[Offset + I] = (uint8_t)(Value >> (8U * I));
    }
}

void WaveHeader(uint8_t Header[WAVE_HEADER_BYTES], uint32_t Frames)
{
    const uint32_t Bytes = Frames * FRAME_BYTES;

    Put(Header, 0, 0x46464952U);                // "RIFF"
    Put(Header, 4U, Bytes + WAVE_HEADER_BYTES - 8U);
    Put(Header, 8U, 0x45564157U);               // "WAVE"
    Put(Header, 12U, 0x20746D66U);              // "fmt "
    Put(Header, 16U, 16U);
    Put(Header, 20U, 1U | (1U << 16));          // PCM, one channel
    Put(Header, 24U, WAVE_RATE);
    Put(Header, 28U, WAVE_RATE * FRAME_BYTES);
    Put(Header, 32U, FRAME_BYTES | (16U << 16));
    Put(Header, 36U, 0x61746164U);              // "data"
    Put(Header, 40U, Bytes);
}

WAVE_LEVEL WaveLevel(const int16_t *Samples, uint32_t Frames)
{
    WAVE_LEVEL Level = { 0, 0, 0 };
    long long  Sum = 0;
    uint32_t   I;

    if (Frames == 0) {
        return Level;
    }
    for (I = 0; I < Frames; I++) {
        Sum += Samples[I];
    }
    Level.Center = (int32_t)(Sum / (long long)Frames);
    Sum = 0;
    for (I = 0; I < Frames; I++) {
        int32_t Distance = Samples[I] - Level.Center;

        Distance = Distance < 0 ? -Distance : Distance;
        Level.Peak = Distance > Level.Peak ? Distance : Level.Peak;
        Sum += Distance;
    }
    Level.Loudness = (int32_t)(Sum / (long long)Frames);
    return Level;
}
