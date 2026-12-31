/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * recording - fills the ring buffer that Windows reads with sound from the bottom microphone.
 *
 * A thread of its own switches the microphone on when a ring is attached and off as soon as it is gone.  If the
 * hardware fails, Windows gets silence at the right speed, so that programs do not hang.
 */
#pragma once

#include "platform.h"

NTSTATUS RecordingOpen(void);
void     RecordingClose(void);
void     RecordingPower(bool On);               // off: returns when the microphone is off

// See ring.h.
void     RecordingAttach(void *Ring, ULONG Size);
void     RecordingDetach(const void *Ring);
void     RecordingRewind(void);
ULONG    RecordingPosition(void);
