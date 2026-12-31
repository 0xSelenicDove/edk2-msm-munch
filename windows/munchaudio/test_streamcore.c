/* Host test of streamcore.c: the messages, byte by byte as the packed C structures of the Linux drivers lay them out */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "streamcore.h"

#pragma pack(push, 1)
typedef struct { uint16_t Pool, Regions; uint32_t Flags, Low, High, Size; } MAP;
typedef struct { uint16_t Flags, Mode, End1, End2; uint32_t Topology; uint16_t Channels, Bits; uint32_t Rate;
                 uint8_t Map[8]; } DEVICE;
typedef struct { uint32_t Flags; uint16_t Sink, Bits; uint32_t Topology, Format; } OPEN;
typedef struct { uint32_t Matrix, Sessions; uint16_t Session, Devices, Device, Pad; } ROUTING;
typedef struct { uint32_t Size; uint16_t Channels, Bits; uint32_t Rate; uint16_t Signed, Reserved; uint8_t Map[8]; } PCM;
typedef struct { uint32_t Low, High, Handle, Size, Number, TimeLow, TimeHigh, Flags; } WRITE;
typedef struct { uint32_t Flags, Source, Topology, Format; uint16_t Bits, Reserved; } OPEN_READ;
typedef struct { uint32_t Param, Size, Frames, FormatSize; uint16_t Channels, Bits; uint32_t Rate; uint16_t Signed;
                 uint16_t Reserved; uint8_t Map[8]; } ENCODER;
typedef struct { uint32_t Low, High, Handle, Size, Number; } READ;
#pragma pack(pop)

#define CHECK(M, S, P, O, Expected)                                                            \
    assert((M).Service == (S) && (M).Port == (P) && (M).Opcode == (O));                        \
    assert((M).Length == sizeof(Expected) && memcmp((M).Words, &(Expected), sizeof(Expected)) == 0)

int main(void)
{
    const MAP      Map = { 3, 1, 0, 0xFE000000, 1, 0x6000 };
    const DEVICE   Device = { 0, 1, 0x1004, 0xFFFF, 0x10312, 2, 16, 48000, { 1, 2 } };
    const OPEN     Open = { 0, 0, 16, 0x10C68, 0x10DA5 };
    const ROUTING  Route = { 0, 1, 1, 1, 7, 0 };
    const PCM      Format = { 20, 2, 16, 48000, 1, 0, { 1, 2 } };
    const uint32_t Run[3] = { 0, 0, 0 };
    const WRITE    Write = { 0xFE001000, 1, 0xABCD, 1920, 5, 0, 0, 0 };
    const uint32_t Handle = 0xABCD;
    const DEVICE    Mic = { 0, 2, 0xB037, 0xFFFF, 0x10312, 1, 16, 48000, { 1 } };
    const OPEN_READ OpenRead = { 0, 0, 0x10C68, 0x10DA5, 16, 0 };
    const ROUTING   FromMic = { 1, 1, 2, 1, 7, 0 };
    const ENCODER   Encoder = { 0x10DA3, 28, 0, 20, 1, 16, 48000, 1, 0, { 1 } };
    const READ      Read = { 0xFE001000, 1, 0xABCD, 960, 5 };
    APR_MESSAGE    M;

    M = StreamMap(0x1FE000000ULL, 0x6000);
    CHECK(M, 7, 0, 0x10D92, Map);
    M = StreamUnmap(0xABCD);
    CHECK(M, 7, 0, 0x10D94, Handle);
    M = StreamOpenDevice();
    CHECK(M, 8, 0x1004, 0x10326, Device);
    M = StreamCloseDevice(7);
    assert(M.Service == 8 && M.Port == 7 && M.Opcode == 0x10327 && M.Length == 0);
    M = StreamOpen();
    CHECK(M, 7, 0x101, 0x10DB3, Open);
    M = StreamClose();
    assert(M.Service == 7 && M.Port == 0x101 && M.Opcode == 0x10BCD && M.Length == 0);
    M = StreamRoute(7);
    CHECK(M, 8, 0, 0x10325, Route);
    M = StreamFormat();
    CHECK(M, 7, 0x101, 0x10D98, Format);
    M = StreamRun();
    CHECK(M, 7, 0x101, 0x10DAA, Run);
    M = StreamWrite(0x1FE001000ULL, 0xABCD, 1920, 5);
    CHECK(M, 7, 0x101, 0x10DAB, Write);
    M = RecordOpenDevice();
    CHECK(M, 8, 0xB037, 0x10326, Mic);
    M = RecordOpen();
    CHECK(M, 7, 0x201, 0x10DB4, OpenRead);
    M = RecordRoute(7);
    CHECK(M, 8, 0, 0x10325, FromMic);
    M = RecordFormat();
    CHECK(M, 7, 0x201, 0x10C10, Encoder);
    M = RecordRun();
    CHECK(M, 7, 0x201, 0x10DAA, Run);
    M = RecordRead(0x1FE001000ULL, 0xABCD, 960, 5);
    CHECK(M, 7, 0x201, 0x10DAC, Read);
    M = RecordClose();
    assert(M.Service == 7 && M.Port == 0x201 && M.Opcode == 0x10BCD && M.Length == 0);
    puts("streamcore: ok");
    return 0;
}
