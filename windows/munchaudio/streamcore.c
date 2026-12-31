/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* streamcore - see streamcore.h.  Message layouts: Linux q6asm.c and q6adm.c */
#include "streamcore.h"
#include "afecore.h"

#define ASM_SERVICE        7U
#define ASM_MAP            0x00010D92U
#define ASM_UNMAP          0x00010D94U
#define ASM_OPEN_WRITE     0x00010DB3U
#define ASM_OPEN_READ      0x00010DB4U
#define ASM_READ           0x00010DACU
#define ASM_SET_ENCODER    0x00010C10U
#define ASM_ENCODER_PCM    0x00010DA3U
#define ASM_FORMAT         0x00010D98U
#define ASM_RUN            0x00010DAAU
#define ASM_CLOSE          0x00010BCDU
#define ASM_NO_EFFECTS     0x00010C68U
#define ASM_FORMAT_PCM     0x00010DA5U
#define ASM_MEMORY_POOL    3U                   // ordinary RAM
#define SESSION            1U
#define SESSION_PORT       ((SESSION << 8) | 1U)
#define RECORD_SESSION     2U
#define RECORD_PORT        ((RECORD_SESSION << 8) | 1U)
#define ADM_SERVICE        8U
#define ADM_OPEN           0x00010326U
#define ADM_CLOSE          0x00010327U
#define ADM_ROUTE          0x00010325U
#define ADM_PLAYBACK       1U
#define ADM_RECORDING      2U
#define ADM_FROM_DEVICES   1U                   // which routing table
#define ADM_NO_ENDPOINT    0xFFFFU
#define ADM_NO_EFFECTS     0x00010312U
#define SAMPLE_RATE        48000U
#define SAMPLE_BITS        16U
#define CHANNELS           2U
#define LEFT_RIGHT         0x0201U              // channel map, one byte each

static uint32_t Pair(uint32_t Low, uint32_t High)
{
    return Low | (High << 16);
}

static APR_MESSAGE Command(uint32_t Service, uint32_t Port, uint32_t Opcode, uint32_t Length)
{
    APR_MESSAGE Message = { 0, 0, 0, 0, { 0 } };

    Message.Service = Service;
    Message.Port = Port;
    Message.Opcode = Opcode;
    Message.Length = Length;
    return Message;
}

APR_MESSAGE StreamMap(uint64_t Address, uint32_t Size)
{
    APR_MESSAGE Message = Command(ASM_SERVICE, 0, ASM_MAP, 20U);

    Message.Words[0] = Pair(ASM_MEMORY_POOL, 1U);
    Message.Words[2] = (uint32_t)Address;
    Message.Words[3] = (uint32_t)(Address >> 32);
    Message.Words[4] = Size;
    return Message;
}

APR_MESSAGE StreamUnmap(uint32_t Handle)
{
    APR_MESSAGE Message = Command(ASM_SERVICE, 0, ASM_UNMAP, 4U);

    Message.Words[0] = Handle;
    return Message;
}

APR_MESSAGE StreamOpenDevice(void)
{
    APR_MESSAGE Message = Command(ADM_SERVICE, AFE_PORT_SPEAKERS, ADM_OPEN, 28U);

    Message.Words[0] = Pair(0, ADM_PLAYBACK);
    Message.Words[1] = Pair(AFE_PORT_SPEAKERS, ADM_NO_ENDPOINT);
    Message.Words[2] = ADM_NO_EFFECTS;
    Message.Words[3] = Pair(CHANNELS, SAMPLE_BITS);
    Message.Words[4] = SAMPLE_RATE;
    Message.Words[5] = LEFT_RIGHT;
    return Message;
}

APR_MESSAGE StreamCloseDevice(uint32_t Device)
{
    return Command(ADM_SERVICE, Device, ADM_CLOSE, 0);
}

APR_MESSAGE StreamOpen(void)
{
    APR_MESSAGE Message = Command(ASM_SERVICE, SESSION_PORT, ASM_OPEN_WRITE, 16U);

    Message.Words[1] = Pair(0, SAMPLE_BITS);
    Message.Words[2] = ASM_NO_EFFECTS;
    Message.Words[3] = ASM_FORMAT_PCM;
    return Message;
}

APR_MESSAGE StreamClose(void)
{
    return Command(ASM_SERVICE, SESSION_PORT, ASM_CLOSE, 0);
}

APR_MESSAGE StreamRoute(uint32_t Device)
{
    APR_MESSAGE Message = Command(ADM_SERVICE, 0, ADM_ROUTE, 16U);

    Message.Words[1] = 1U;                      // one session
    Message.Words[2] = Pair(SESSION, 1U);       // to one device
    Message.Words[3] = Device;
    return Message;
}

APR_MESSAGE StreamFormat(void)
{
    APR_MESSAGE Message = Command(ASM_SERVICE, SESSION_PORT, ASM_FORMAT, 24U);

    Message.Words[0] = 20U;                     // bytes that follow
    Message.Words[1] = Pair(CHANNELS, SAMPLE_BITS);
    Message.Words[2] = SAMPLE_RATE;
    Message.Words[3] = 1U;                      // signed
    Message.Words[4] = LEFT_RIGHT;
    return Message;
}

APR_MESSAGE StreamRun(void)
{
    return Command(ASM_SERVICE, SESSION_PORT, ASM_RUN, 12U);
}

APR_MESSAGE StreamWrite(uint64_t Address, uint32_t Handle, uint32_t Bytes, uint32_t Number)
{
    APR_MESSAGE Message = Command(ASM_SERVICE, SESSION_PORT, STREAM_WRITE, 32U);

    Message.Words[0] = (uint32_t)Address;
    Message.Words[1] = (uint32_t)(Address >> 32);
    Message.Words[2] = Handle;
    Message.Words[3] = Bytes;
    Message.Words[4] = Number;
    return Message;
}

APR_MESSAGE RecordOpenDevice(void)
{
    APR_MESSAGE Message = Command(ADM_SERVICE, AFE_PORT_MIC, ADM_OPEN, 28U);

    Message.Words[0] = Pair(0, ADM_RECORDING);
    Message.Words[1] = Pair(AFE_PORT_MIC, ADM_NO_ENDPOINT);
    Message.Words[2] = ADM_NO_EFFECTS;
    Message.Words[3] = Pair(1U, SAMPLE_BITS);
    Message.Words[4] = SAMPLE_RATE;
    Message.Words[5] = 1U;                      // one channel
    return Message;
}

APR_MESSAGE RecordOpen(void)
{
    APR_MESSAGE Message = Command(ASM_SERVICE, RECORD_PORT, ASM_OPEN_READ, 20U);

    Message.Words[2] = ASM_NO_EFFECTS;
    Message.Words[3] = ASM_FORMAT_PCM;
    Message.Words[4] = SAMPLE_BITS;
    return Message;
}

APR_MESSAGE RecordClose(void)
{
    return Command(ASM_SERVICE, RECORD_PORT, ASM_CLOSE, 0);
}

APR_MESSAGE RecordRoute(uint32_t Device)
{
    APR_MESSAGE Message = Command(ADM_SERVICE, 0, ADM_ROUTE, 16U);

    Message.Words[0] = ADM_FROM_DEVICES;
    Message.Words[1] = 1U;                      // one session
    Message.Words[2] = Pair(RECORD_SESSION, 1U);
    Message.Words[3] = Device;
    return Message;
}

APR_MESSAGE RecordFormat(void)
{
    APR_MESSAGE Message = Command(ASM_SERVICE, RECORD_PORT, ASM_SET_ENCODER, 36U);

    Message.Words[0] = ASM_ENCODER_PCM;
    Message.Words[1] = 28U;                     // bytes that follow
    Message.Words[3] = 20U;                     // of them the format
    Message.Words[4] = Pair(1U, SAMPLE_BITS);
    Message.Words[5] = SAMPLE_RATE;
    Message.Words[6] = 1U;                      // signed
    Message.Words[7] = 1U;                      // one channel
    return Message;
}

APR_MESSAGE RecordRun(void)
{
    return Command(ASM_SERVICE, RECORD_PORT, ASM_RUN, 12U);
}

APR_MESSAGE RecordRead(uint64_t Address, uint32_t Handle, uint32_t Bytes, uint32_t Number)
{
    APR_MESSAGE Message = Command(ASM_SERVICE, RECORD_PORT, ASM_READ, 20U);

    Message.Words[0] = (uint32_t)Address;
    Message.Words[1] = (uint32_t)(Address >> 32);
    Message.Words[2] = Handle;
    Message.Words[3] = Bytes;
    Message.Words[4] = Number;
    return Message;
}
