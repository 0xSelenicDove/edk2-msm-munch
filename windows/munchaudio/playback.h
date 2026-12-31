/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * playback - plays the ring buffer that Windows fills.
 *
 * A thread of its own switches the speakers on when a ring is attached and off again a few seconds after the last one
 * is gone.  If the hardware fails, it goes on taking sound at the right speed, so that programs do not hang.
 */
#pragma once

#include "platform.h"

NTSTATUS PlaybackOpen(void);
void     PlaybackClose(void);
void     PlaybackPower(bool On);                // off: returns when the speakers are off

// See ring.h.
void     PlaybackAttach(void *Ring, ULONG Size);
void     PlaybackDetach(const void *Ring);
void     PlaybackRewind(void);
ULONG    PlaybackPosition(void);

LONG     PlaybackVolume(ULONG Channel); // in 1/65536 dB
void     PlaybackSetVolume(ULONG Channel, LONG Decibels);
bool     PlaybackIsMuted(void);
void     PlaybackMute(bool Muted);
