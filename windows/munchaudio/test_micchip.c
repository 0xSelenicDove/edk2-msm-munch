/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host test of micchip.c: a chip that remembers its registers */
#include "micchip.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t  Chip[0x10000];
    uint32_t Answer;
    uint32_t Answers;
    uint32_t Us;
    uint32_t PowerUs;                           // when the microphone got its voltage
    bool     ReadOnly;
} FAKE;

static uint32_t Read(void *Context, uint32_t Offset)
{
    FAKE *Fake = Context;

    if (Offset == 0x30CU) {
        return Fake->Answers << 16;
    }
    if (Offset == 0x318U) {
        Fake->Answers = 0;
        return Fake->Answer;
    }
    return Offset == 0 ? 0x01050001U : 0;
}

static void Write(void *Context, uint32_t Offset, uint32_t Value)
{
    FAKE    *Fake = Context;
    uint32_t Register = Value & 0xFFFFU;

    if (Offset == 0x304U) {
        Fake->Answers = 1U;
        Fake->Answer = ((Value >> 16) & 0xFU) << 8 | Fake->Chip[Register];
    } else if (Offset == 0x300U && !Fake->ReadOnly) {
        assert(Register >= 0x3000U);
        Fake->Chip[Register] = (uint8_t)(Value >> 24);
        Fake->PowerUs = Register == 0x3022U && (Value >> 30) == 1U ? Fake->Us : Fake->PowerUs;
    }
}

static void PauseUs(void *Context, uint32_t Us)
{
    ((FAKE *)Context)->Us += Us;
}

int main(void)
{
    static FAKE Fake;
    SWR_IO      Io = { &Fake, Read, Write, PauseUs };
    SWR_BUS     Bus;
    uint32_t    Version;

    assert(SwrStart(&Bus, &Io, &Version));
    Fake.Chip[0x300E] = 0xA0U;                  // bits that are not ours
    assert(MicChipOn(&Bus, 1U));
    assert(Fake.Chip[0x3103] == 0xCEU && Fake.Chip[0x3001] == 0x80U);
    assert(Fake.Chip[0x3022] == 0x63U);         // on, 2.75 V
    assert(Fake.Chip[0x300E] == 0xB4U);
    assert(Fake.Chip[0x3410] == 3U && Fake.Chip[0x300F] == 0 && (Fake.Chip[0x3409] & 0x10U) != 0);
    assert(Fake.Us - Fake.PowerUs >= 10000U);
    memset(Fake.Chip, 0, sizeof(Fake.Chip));
    Fake.ReadOnly = true;
    assert(!MicChipOn(&Bus, 1U));
    puts("micchip: ok");
    return 0;
}
