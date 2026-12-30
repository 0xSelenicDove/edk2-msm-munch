/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* tunecore - a short quiet test tune: three notes on the left, the same three on the right, then both together. */
#pragma once

#include "types.h"

#define TUNE_NOTES        7U
#define TUNE_NOTE_FRAMES  14400U                // 300 ms at 48 kHz
#define TUNE_FRAMES       (TUNE_NOTES * TUNE_NOTE_FRAMES)
#define TUNE_PEAK         3000                  // of 32767

// Writes Count stereo frames from Position on, silence after the end.  Returns how many belong to the tune.
uint32_t TuneFill(int16_t *Samples, uint32_t Count, uint32_t Position);
