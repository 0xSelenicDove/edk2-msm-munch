/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* ring - the nonpaged buffer of 16-bit sound that Windows and this driver share; at least 40 ms. */
#pragma once

#include "platform.h"
#include "playcore.h"

#define RING_BLOCK_FRAMES  480U                 // 10 ms of the built-in speakers or microphone

extern const PLAY_FORMAT RingBuiltInFormat;

typedef struct {
    const PLAY_FORMAT *Format;
    KSPIN_LOCK         Lock;
    int16_t           *Samples;                 // NULL: Windows has stopped
    ULONG              Size;
    ULONG              Offset;
    ULONG64            Moved;                   // bytes since the start of the stream
    ULONG64            MovedTime;
} RING;

void  RingInit(RING *Ring, const PLAY_FORMAT *Format);
void  RingAttach(RING *Ring, void *Samples, ULONG Size);
void  RingDetach(RING *Ring, const void *Samples);      // not touched any more afterwards
void  RingRewind(RING *Ring);
bool  RingIsAttached(RING *Ring);
ULONG RingPosition(RING *Ring);                 // offset in bytes; at any IRQL up to DISPATCH_LEVEL

// One block from or to Windows; at any IRQL up to DISPATCH_LEVEL.  False if Windows has stopped.
// Volume is only touched under the lock.
bool  RingFetch(RING *Ring, int16_t *Samples, uint32_t Count, PLAY_VOLUME *Volume);
bool  RingStore(RING *Ring, const int16_t *Mono, uint32_t Count);
