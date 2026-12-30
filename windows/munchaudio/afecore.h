/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* afecore - messages for the ADSP's audio ports (AFE): the clock and format of the speaker link. */
#pragma once

#include "aprmessage.h"

#define AFE_SERVICE         4U
#define AFE_PORT_SPEAKERS   0x1004U             // tertiary MI2S, playback
#define AFE_SET_PORT        0x000100EFU
#define AFE_SET_SERVICE     0x000100F3U
#define AFE_PORT_START      0x000100E5U
#define AFE_PORT_STOP       0x000100E6U

// Bit clock for 48 kHz with two 16-bit slots, made by the ADSP.
APR_MESSAGE AfeSpeakerClock(bool On);
APR_MESSAGE AfeSpeakerFormat(void);
APR_MESSAGE AfeSpeakerPort(bool Start);
