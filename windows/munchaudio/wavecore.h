/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* wavecore - header of a sound file and loudness of a recording: 48 kHz, 16-bit, one channel. */
#pragma once

#include "types.h"

#define WAVE_HEADER_BYTES  44U
#define WAVE_RATE          48000U

typedef struct {
    int32_t Center;                             // average, 0 if there is no offset
    int32_t Peak;                               // furthest from the center
    int32_t Loudness;                           // average distance from the center
} WAVE_LEVEL;

void       WaveHeader(uint8_t Header[WAVE_HEADER_BYTES], uint32_t Frames);
WAVE_LEVEL WaveLevel(const int16_t *Samples, uint32_t Frames);
