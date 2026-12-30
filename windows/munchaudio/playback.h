/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * playback - plays the ring buffer that Windows fills.
 *
 * One thread owns the audio processor and the speakers.  It switches them on when a ring is attached and off again a few
 * seconds after the last one is gone.  If the hardware fails, it goes on taking sound at the right speed, so that
 * programs do not hang.
 */
#pragma once

#include "platform.h"

// Starts the audio processor once to see that it works.
NTSTATUS PlaybackOpen(void);
void     PlaybackClose(void);

// Ring: 48 kHz, 16-bit stereo, nonpaged, at least 40 ms.  After PlaybackDetach it is not touched any more.
void     PlaybackAttach(const void *Ring, ULONG Size);
void     PlaybackDetach(const void *Ring);      // does nothing if another ring is attached
void     PlaybackRewind(void);
ULONG    PlaybackPosition(void);        // offset in the ring, in bytes; at any IRQL up to DISPATCH_LEVEL

LONG     PlaybackVolume(ULONG Channel); // in 1/65536 dB
void     PlaybackSetVolume(ULONG Channel, LONG Decibels);
bool     PlaybackIsMuted(void);
void     PlaybackMute(bool Muted);

// Off: returns when the audio processor is stopped.  On: it starts again with the next sound.
void     PlaybackPower(bool On);
