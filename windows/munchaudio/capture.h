/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* capture - record 48 kHz, 16-bit, one channel into Windows memory through the audio processor. */
#pragma once

#include "platform.h"

#define CAPTURE_BLOCK_FRAMES  480U              // 10 ms

// Takes the next samples; false ends the recording.
typedef bool CAPTURE_TAKE(const int16_t *Samples, uint32_t Count);

// The microphone must be open.  Call CaptureStop afterwards, also after a failure.
bool CaptureStart(void);
bool CaptureRun(CAPTURE_TAKE *Take);
void CaptureStop(void);
// The buffer stays after CaptureStop.  Only after AdspStop, in case the audio processor did not let go of it.
void CaptureFree(void);
