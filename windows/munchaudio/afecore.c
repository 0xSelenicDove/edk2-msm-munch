/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* afecore - see afecore.h.  Message layouts: Linux q6afe.c and Qualcomm's apr_audio-v2.h */
#include "afecore.h"

#define MODULE_PORT       0x0001020CU
#define PARAM_I2S         0x0001020DU
#define PARAM_CODEC_DMA   0x000102B8U
#define MODULE_CLOCK      0x0001028FU
#define PARAM_CLOCK       0x00010290U
#define CLOCK_TERTIARY    0x104U                // bit clock, made inside
#define CLOCK_NO_DIVIDER  1U
#define SAMPLE_RATE       48000U
#define SAMPLE_BITS       16U
#define SLOTS             2U
#define DATA_LINE_1       2U                    // the amps listen on the second data line
#define STEREO            1U
#define SYNC_INTERNAL     1U
#define PARAM_HEADER      12U
#define ENVELOPE          16U

static uint32_t Pair(uint32_t Low, uint32_t High)
{
    return Low | (High << 16);
}

APR_MESSAGE AfePower(uint32_t Block)
{
    // After the block: who asks, 8 characters.
    APR_MESSAGE Message = { AFE_SERVICE, 0, AFE_POWER_ON, 12U, { 0, 0x636E756DU, 0x00000068U } };

    Message.Words[0] = Block;
    return Message;
}

APR_MESSAGE AfePowerOff(uint32_t Block, uint32_t Handle)
{
    APR_MESSAGE Message = { AFE_SERVICE, 0, AFE_POWER_OFF, 8U, { 0 } };

    Message.Words[0] = Block;
    Message.Words[1] = Handle;
    return Message;
}

APR_MESSAGE AfeClock(uint32_t Clock, uint32_t Hz, bool On)
{
    APR_MESSAGE Message = { AFE_SERVICE, 0, AFE_SET_SERVICE, ENVELOPE + PARAM_HEADER + 20U,
        { PARAM_HEADER + 20U, 0, 0, 0, MODULE_CLOCK, PARAM_CLOCK, 20U,
          1U, 0, 0, CLOCK_NO_DIVIDER, 0 } };

    Message.Words[8] = Clock;
    Message.Words[9] = Hz;
    Message.Words[11] = On ? 1U : 0U;
    return Message;
}

APR_MESSAGE AfeSpeakerClock(bool On)
{
    return AfeClock(CLOCK_TERTIARY, SAMPLE_RATE * SAMPLE_BITS * SLOTS, On);
}

APR_MESSAGE AfeSpeakerFormat(void)
{
    APR_MESSAGE Message = { AFE_SERVICE, 0, AFE_SET_PORT, ENVELOPE + PARAM_HEADER + 20U,
        { 0, 0, 0, 0, MODULE_PORT, PARAM_I2S, 20U, 1U, 0, 0, SAMPLE_RATE, 0 } };

    Message.Words[0] = Pair(AFE_PORT_SPEAKERS, PARAM_HEADER + 20U);
    Message.Words[8] = Pair(SAMPLE_BITS, DATA_LINE_1);
    Message.Words[9] = Pair(STEREO, SYNC_INTERNAL);
    return Message;
}

static APR_MESSAGE Port(uint32_t Number, bool Start)
{
    APR_MESSAGE Message = { AFE_SERVICE, 0, 0, 4U, { 0 } };

    Message.Words[0] = Number;
    Message.Opcode = Start ? AFE_PORT_START : AFE_PORT_STOP;
    return Message;
}

APR_MESSAGE AfeSpeakerPort(bool Start)
{
    return Port(AFE_PORT_SPEAKERS, Start);
}

APR_MESSAGE AfeMicFormat(void)
{
    APR_MESSAGE Message = { AFE_SERVICE, 0, AFE_SET_PORT, ENVELOPE + PARAM_HEADER + 16U,
        { 0, 0, 0, 0, MODULE_PORT, PARAM_CODEC_DMA, 16U, 1U, SAMPLE_RATE, SAMPLE_BITS, 0 } };

    Message.Words[0] = Pair(AFE_PORT_MIC, PARAM_HEADER + 16U);
    Message.Words[10] = Pair(1U, 1U);           // one channel, the first
    return Message;
}

APR_MESSAGE AfeMicPort(bool Start)
{
    return Port(AFE_PORT_MIC, Start);
}
