/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* afecore - messages for the ADSP's audio ports (AFE): the clock and format of the speaker link. */
#pragma once

#include "aprmessage.h"

#define AFE_SERVICE         4U
#define AFE_PORT_SPEAKERS   0x1004U             // tertiary MI2S, playback
#define AFE_PORT_MIC        0xB037U             // TX codec DMA 3, recording
#define AFE_SET_PORT        0x000100EFU
#define AFE_SET_SERVICE     0x000100F3U
#define AFE_PORT_START      0x000100E5U
#define AFE_PORT_STOP       0x000100E6U
#define AFE_POWER_ON        0x000100F4U
#define AFE_POWER_GRANTED   0x000100F5U         // answer to AfePower: the handle
#define AFE_POWER_OFF       0x000100F6U

// Hardware next to the audio processor that it can power for us.
#define AFE_BLOCK_MACRO       3U
#define AFE_BLOCK_CODEC       4U
#define AFE_CLOCK_VA_CORE     0x30BU
#define AFE_CLOCK_TX_CORE     0x30CU
#define AFE_CLOCK_TX_CORE_2X  0x30DU

APR_MESSAGE AfePower(uint32_t Block);
APR_MESSAGE AfePowerOff(uint32_t Block, uint32_t Handle);
APR_MESSAGE AfeClock(uint32_t Clock, uint32_t Hz, bool On);

// Bit clock for 48 kHz with two 16-bit slots, made by the ADSP.
APR_MESSAGE AfeSpeakerClock(bool On);
APR_MESSAGE AfeSpeakerFormat(void);
APR_MESSAGE AfeSpeakerPort(bool Start);
// 48 kHz, 16-bit, one channel from the TX macro.
APR_MESSAGE AfeMicFormat(void);
APR_MESSAGE AfeMicPort(bool Start);
