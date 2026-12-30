/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* afecore - messages for the ADSP's audio ports (AFE): the clock and format of the speaker link, and test tones. */
#pragma once

#include "types.h"

#define AFE_SERVICE         4U
#define AFE_PORT_SPEAKERS   0x1004U             // tertiary MI2S, playback
#define AFE_SET_PORT        0x000100EFU
#define AFE_SET_SERVICE     0x000100F3U
#define AFE_PORT_START      0x000100E5U
#define AFE_PORT_STOP       0x000100E6U
#define AFE_TONE            0x00010102U
#define AFE_MESSAGE_WORDS   16U
#define AFE_TONE_MAX_MS     500U
#define AFE_TONE_MAX_GAIN   0x0800U

typedef struct {
    uint32_t Opcode;
    uint32_t Length;                            // bytes
    uint32_t Words[AFE_MESSAGE_WORDS];
} AFE_MESSAGE;

// Bit clock for 48 kHz with two 16-bit slots, made by the ADSP.
AFE_MESSAGE AfeSpeakerClock(bool On);
AFE_MESSAGE AfeSpeakerFormat(void);
AFE_MESSAGE AfeSpeakerPort(bool Start);
// The ADSP makes the tone itself and stops by itself.  Duration and gain are cut to the limits above.
AFE_MESSAGE AfeSpeakerTone(uint32_t DurationMs, uint32_t Gain);
