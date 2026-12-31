/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host test of wavecore.c */
#include "wavecore.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    const uint8_t Expected[WAVE_HEADER_BYTES] = {
        'R', 'I', 'F', 'F', 0x24, 0x77, 0x01, 0x00, 'W', 'A', 'V', 'E',         // 96000 + 36
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0, 0x80, 0xBB, 0, 0, 0x00, 0x77, 0x01, 0, 2, 0, 16, 0,
        'd', 'a', 't', 'a', 0x00, 0x77, 0x01, 0x00 };
    const int16_t Loud[4] = { 32767, -32768, 32767, -32768 };
    const int16_t Shifted[4] = { 110, 90, 110, 90 };
    uint8_t       Header[WAVE_HEADER_BYTES];
    WAVE_LEVEL    Level;

    WaveHeader(Header, 48000U);
    assert(memcmp(Header, Expected, sizeof(Header)) == 0);
    Level = WaveLevel(Shifted, 4U);
    assert(Level.Center == 100 && Level.Peak == 10 && Level.Loudness == 10);
    Level = WaveLevel(Loud, 4U);
    assert(Level.Peak >= 32767 && Level.Loudness >= 32767);
    Level = WaveLevel(Loud, 0);
    assert(Level.Center == 0 && Level.Peak == 0 && Level.Loudness == 0);
    puts("wavecore: ok");
    return 0;
}
