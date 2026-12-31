/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* ring - the buffer that Windows and one of our threads share: 48 kHz, 16-bit stereo, nonpaged, at least 40 ms. */
#pragma once

#include "platform.h"
#include "playcore.h"

#define RING_BLOCK_FRAMES  480U                 // 10 ms; our threads move that much at a time

typedef struct {
    KSPIN_LOCK Lock;
    int16_t   *Samples;                         // NULL: Windows has stopped
    ULONG      Size;
    ULONG      Offset;
    ULONG64    Moved;                           // bytes since the start of the stream
    ULONG64    MovedTime;
} RING;

void  RingInit(RING *Ring);
void  RingAttach(RING *Ring, void *Samples, ULONG Size);
void  RingDetach(RING *Ring, const void *Samples);      // not touched any more afterwards
void  RingRewind(RING *Ring);
bool  RingIsAttached(RING *Ring);
ULONG RingPosition(RING *Ring);                 // offset in bytes; at any IRQL up to DISPATCH_LEVEL

// One block from or to Windows.  False if Windows has stopped.  Volume is only touched under the lock.
bool  RingFetch(RING *Ring, int16_t *Stereo, uint32_t Count, PLAY_VOLUME *Volume);
bool  RingStore(RING *Ring, const int16_t *Mono, uint32_t Count);
