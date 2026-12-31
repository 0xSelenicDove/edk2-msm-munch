/* Host test of afecore.c: the messages, byte by byte as the packed C structures of the Linux drivers lay them out */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "afecore.h"

#pragma pack(push, 1)
typedef struct { uint16_t Port, Size; uint32_t Low, High, Handle, Module, Param; uint16_t ParamSize, Reserved;
                 uint32_t Version; uint16_t Bits, Line, Stereo, Sync; uint32_t Rate; uint16_t Format, Reserved2; } I2S;
typedef struct { uint32_t Size, Low, High, Handle, Module, Param; uint16_t ParamSize, Reserved;
                 uint32_t Version, Id, Hz; uint16_t Attribute, Root; uint32_t Enable; } CLOCK;
typedef struct { uint16_t Port, Size; uint32_t Low, High, Handle, Module, Param;
                 uint16_t ParamSize, Reserved; uint32_t Version, Rate; uint16_t Bits, Format, Channels, Mask; } CODEC;
#pragma pack(pop)

int main(void)
{
    const I2S   Format = { 0x1004, 32, 0, 0, 0, 0x1020C, 0x1020D, 20, 0, 1, 16, 2, 1, 1, 48000, 0, 0 };
    const CLOCK Clock = { 32, 0, 0, 0, 0x1028F, 0x10290, 20, 0, 1, 0x104, 1536000, 1, 0, 1 };
    const CODEC Mic = { 0xB037, 28, 0, 0, 0, 0x1020C, 0x102B8, 16, 0, 1, 48000, 16, 0, 1, 1 };
    APR_MESSAGE M = AfeSpeakerFormat();

    assert(M.Service == 4 && M.Port == 0 && M.Opcode == 0x100EF && M.Length == sizeof(Format) && memcmp(M.Words, &Format, sizeof(Format)) == 0);
    M = AfeSpeakerClock(true);
    assert(M.Opcode == 0x100F3 && M.Length == sizeof(Clock) && memcmp(M.Words, &Clock, sizeof(Clock)) == 0);
    M = AfeSpeakerClock(false);
    assert(M.Words[11] == 0);
    M = AfeClock(AFE_CLOCK_TX_CORE, 19200000, true);
    assert(M.Words[8] == 0x30C && M.Words[9] == 19200000 && M.Words[11] == 1);
    M = AfePower(AFE_BLOCK_CODEC);
    assert(M.Service == 4 && M.Opcode == 0x100F4 && M.Length == 12 && M.Words[0] == 4 && strcmp((char *)&M.Words[1], "munch") == 0);
    M = AfePowerOff(AFE_BLOCK_MACRO, 0x1234);
    assert(M.Opcode == 0x100F6 && M.Length == 8 && M.Words[0] == 3 && M.Words[1] == 0x1234);
    M = AfeSpeakerPort(true);
    assert(M.Opcode == 0x100E5 && M.Length == 4 && M.Words[0] == 0x1004);
    assert(AfeSpeakerPort(false).Opcode == 0x100E6);
    M = AfeMicFormat();
    assert(M.Opcode == 0x100EF && M.Length == sizeof(Mic) && memcmp(M.Words, &Mic, sizeof(Mic)) == 0);
    M = AfeMicPort(true);
    assert(M.Opcode == 0x100E5 && M.Length == 4 && M.Words[0] == 0xB037);
    puts("afecore: ok");
    return 0;
}
