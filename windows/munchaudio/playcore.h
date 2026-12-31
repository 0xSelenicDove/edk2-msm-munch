/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* playcore - volume, and 16-bit sound from and to the ring buffer that Windows fills or reads. */
#pragma once

#include "types.h"

#define PLAY_CHANNELS     2U                    // the built-in speakers and microphone
#define PLAY_FRAME_BYTES  4U
#define PLAY_RATE         48000U
#define PLAY_FULL         32768                 // volume 1.0
#define PLAY_DB           65536                 // Windows counts volume in 1/65536 dB
#define PLAY_LOWEST_DB    (-96 * PLAY_DB)       // silence from here on

typedef struct {
    int32_t Target[PLAY_CHANNELS];
    int32_t Now[PLAY_CHANNELS];                 // follows Target within 10 ms, so that changes do not click
} PLAY_VOLUME;

// The sound in a ring buffer.
typedef struct {
    uint32_t Rate;
    uint32_t Channels;                          // 1 or 2
    uint32_t BlockFrames;                       // our side moves about that much at a time
} PLAY_FORMAT;

uint32_t PlayFrameBytes(const PLAY_FORMAT *Format);

// 0..PLAY_FULL.  Never louder than the original.
int32_t PlayGain(int32_t Decibels);

// Copies Count frames from the ring and returns the next offset.  Size and Offset: bytes, whole frames.
uint32_t PlayCopy(int16_t *Out, uint32_t Count, const int16_t *Ring, uint32_t Size, uint32_t Offset,
                  PLAY_VOLUME *Volume, uint32_t Channels);

// The opposite for a microphone: one channel in, the same on all channels of the ring.
uint32_t PlayStore(int16_t *Ring, uint32_t Size, uint32_t Offset, const int16_t *Mono, uint32_t Count,
                   uint32_t Channels);
// The largest distance from zero.
int32_t  PlayPeak(const int16_t *Samples, uint32_t Count);

// Where the sound is, in bytes since the start: moves evenly through the last block that was read, never back and never
// past what was read.  Elapsed: 100 ns units since that block was read.
uint64_t PlayPosition(uint64_t Read, const PLAY_FORMAT *Format, uint64_t Elapsed);
