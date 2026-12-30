/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host test for swrcore: a made-up master with the microphone chip as number 2. */
#include "swrcore.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define WORDS (SWR_REGISTERS / 4U)

typedef struct {
    uint32_t Registers[WORDS];
    uint32_t Us;                                // time that has passed
    uint32_t AttachUs;
    uint32_t Answers;                           // in the FIFO
    uint32_t Answer;
    uint32_t WrongAnswers;                      // to give before the right one
    bool     Dead;
} MASTER;

static uint32_t Read(void *Context, uint32_t Offset)
{
    MASTER *Master = Context;

    assert(Offset < SWR_REGISTERS && Offset % 4U == 0);
    if (Offset == 0x1090U) {
        return Master->Us >= Master->AttachUs ? 1U << 4 : 0;
    }
    if (Offset == 0x30CU) {
        return Master->Answers << 16;
    }
    if (Offset == 0x318U) {
        assert(Master->Answers != 0);           // reading an empty FIFO is an error on the real one
        Master->Answers--;
        return Master->Answer;
    }
    return Master->Registers[Offset / 4U];
}

static void Write(void *Context, uint32_t Offset, uint32_t Value)
{
    MASTER *Master = Context;

    assert(Offset < SWR_REGISTERS && Offset % 4U == 0);
    Master->Registers[Offset / 4U] = Value;
    if (Offset != 0x304U || Master->Dead) {
        return;
    }
    assert((Value >> 24) == 1U && ((Value >> 20) & 0xFU) == 2U);        // one byte from chip 2
    Master->Answers++;
    Master->Answer = ((Value >> 16) & 0xFU) << 8 | ((Value & 0xFFFFU) == 0x3401U ? 0x0DU : 0xEEU);
    if (Master->WrongAnswers != 0) {
        Master->WrongAnswers--;
        Master->Answer ^= 0xF00U;
    }
}

static void PauseUs(void *Context, uint32_t Us)
{
    ((MASTER *)Context)->Us += Us;
}

static MASTER NewMaster(void)
{
    MASTER Master;

    memset(&Master, 0, sizeof(Master));
    Master.Registers[0] = 0x01050001U;
    Master.Registers[0x540U / 4U] = 0x01170223U;                        // chip 2
    Master.Registers[0x544U / 4U] = 0x0000000DU;
    Master.Registers[0x1048U / 4U] = 0x00000004U;
    return Master;
}

static void TestStart(void)
{
    MASTER   Master = NewMaster();
    SWR_IO   Io = { &Master, Read, Write, PauseUs };
    SWR_BUS  Bus;
    uint32_t Version = 0;

    assert(SwrStart(&Bus, &Io, &Version) && Version == 0x01050001U);
    assert(Master.Registers[0x101CU / 4U] == 0xFU);                     // 50 rows, 16 columns
    assert(Master.Registers[0x500U / 4U] == 1U);
    assert(Master.Registers[0x1048U / 4U] == 0x003E0004U);
    assert(Master.Registers[0x1044U / 4U] == 2U);
    assert(Master.Registers[0x314U / 4U] == 0x80000007U);
    assert(Master.Registers[0x4U / 4U] == 3U);
}

static void TestUnknownMasterIsLeftAlone(void)
{
    MASTER   Master = NewMaster();
    SWR_IO   Io = { &Master, Read, Write, PauseUs };
    SWR_BUS  Bus;
    uint32_t Version;

    Master.Registers[0] = 0xFFFFFFFFU;
    assert(!SwrStart(&Bus, &Io, &Version) && Version == 0xFFFFFFFFU);
    assert(Master.Registers[0x500U / 4U] == 0 && Master.Registers[0x1044U / 4U] == 0);
}

static void TestFind(void)
{
    MASTER   Master = NewMaster();
    SWR_IO   Io = { &Master, Read, Write, PauseUs };
    SWR_BUS  Bus;
    uint32_t Version;

    Master.AttachUs = 20000U;
    assert(SwrStart(&Bus, &Io, &Version));
    assert(SwrDevice(&Bus, 2U) == 0);                                   // not yet
    assert(SwrFind(&Bus, SWR_WCD938X_TX) == 2U);
    assert(SwrDevice(&Bus, 2U) == SWR_WCD938X_TX && SwrDevice(&Bus, 1U) == 0);
    assert(SwrDevice(&Bus, 0) == 0 && SwrDevice(&Bus, SWR_MAX_DEVICES + 1U) == 0);
    assert(SwrFind(&Bus, 0x240217010D00ULL) == 0);
}

static void TestRead(void)
{
    MASTER   Master = NewMaster();
    SWR_IO   Io = { &Master, Read, Write, PauseUs };
    SWR_BUS  Bus;
    uint32_t Version;
    uint32_t I;
    uint8_t  Value = 0;

    assert(SwrStart(&Bus, &Io, &Version));
    for (I = 0; I < 40U; I++) {                                         // the command numbers wrap around
        assert(SwrReadChip(&Bus, 2U, 0x3401U, &Value) && Value == 0x0DU);
    }
    Master.Answers = 3U;                                                // left over
    assert(SwrReadChip(&Bus, 2U, 0x3402U, &Value) && Value == 0xEEU);
    Master.WrongAnswers = 1U;
    assert(SwrReadChip(&Bus, 2U, 0x3401U, &Value) && Value == 0x0DU);
    Master.WrongAnswers = 100U;
    assert(!SwrReadChip(&Bus, 2U, 0x3401U, &Value));
    Master.WrongAnswers = 0;
    Master.Answers = 0;
    Master.Dead = true;
    assert(!SwrReadChip(&Bus, 2U, 0x3401U, &Value));
}

int main(void)
{
    TestStart();
    TestUnknownMasterIsLeftAlone();
    TestFind();
    TestRead();
    puts("swrcore: ok");
    return 0;
}
