/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* afecore - see afecore.h.  Message layouts: Linux q6afe.c and Qualcomm's apr_audio-v2.h */
#include "afecore.h"

#define MODULE_PORT       0x0001020CU
#define PARAM_I2S         0x0001020DU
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

APR_MESSAGE AfeSpeakerClock(bool On)
{
    APR_MESSAGE Message = { AFE_SERVICE, 0, AFE_SET_SERVICE, ENVELOPE + PARAM_HEADER + 20U,
        { PARAM_HEADER + 20U, 0, 0, 0, MODULE_CLOCK, PARAM_CLOCK, 20U,
          1U, CLOCK_TERTIARY, 0, CLOCK_NO_DIVIDER, 0 } };

    Message.Words[9] = SAMPLE_RATE * SAMPLE_BITS * SLOTS;
    Message.Words[11] = On ? 1U : 0U;
    return Message;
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

APR_MESSAGE AfeSpeakerPort(bool Start)
{
    APR_MESSAGE Message = { AFE_SERVICE, 0, 0, 4U, { AFE_PORT_SPEAKERS } };

    Message.Opcode = Start ? AFE_PORT_START : AFE_PORT_STOP;
    return Message;
}
