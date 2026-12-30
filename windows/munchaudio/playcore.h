/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* playcore - volume, and reading 16-bit stereo from the ring buffer that Windows fills. */
#pragma once

#include "types.h"

#define PLAY_CHANNELS     2U
#define PLAY_FRAME_BYTES  4U
#define PLAY_RATE         48000U
#define PLAY_FULL         32768                 // volume 1.0
#define PLAY_DB           65536                 // Windows counts volume in 1/65536 dB
#define PLAY_LOWEST_DB    (-96 * PLAY_DB)       // silence from here on

typedef struct {
    int32_t Target[PLAY_CHANNELS];
    int32_t Now[PLAY_CHANNELS];                 // follows Target within 10 ms, so that changes do not click
} PLAY_VOLUME;

// 0..PLAY_FULL.  Never louder than the original.
int32_t PlayGain(int32_t Decibels);

// Copies Count frames from the ring and returns the next offset.  Size and Offset: bytes, whole frames.
uint32_t PlayCopy(int16_t *Out, uint32_t Count, const int16_t *Ring, uint32_t Size, uint32_t Offset, PLAY_VOLUME *Volume);

// Where the sound is, in bytes since the start: moves evenly through the last block that was read, never back and never
// past what was read.  Elapsed: 100 ns units since that block was read.
uint64_t PlayPosition(uint64_t Read, uint32_t BlockBytes, uint64_t Elapsed);
