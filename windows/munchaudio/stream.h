/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* stream - play 48 kHz 16-bit stereo from Windows memory through the audio processor. */
#pragma once

#include "platform.h"

#define STREAM_BLOCKS        8U
#define STREAM_BLOCK_FRAMES  480U               // 10 ms

// Writes Count frames from Position on and returns how many are valid; 0 ends the stream.
typedef uint32_t STREAM_FILL(int16_t *Samples, uint32_t Count, uint32_t Position);
// Asked a few times per second; false stops the stream.
typedef bool STREAM_CHECK(void);

// The speaker port must be running.  Call StreamStop afterwards, also after a failure.
bool StreamStart(void);
bool StreamPlay(STREAM_FILL *Fill, STREAM_CHECK *Check);
void StreamStop(void);
// The buffer stays after StreamStop.  Only after AdspStop, in case the audio processor did not let go of it.
void StreamFree(void);
