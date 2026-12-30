/* Host test of tunecore.c: quiet, no clicks, the right notes on the right side */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tunecore.h"

#define CHUNK     480U
#define MAX_STEP  650                           // steepest slope of 1568 Hz at the peak is 616 per frame

static int16_t mAll[2 * TUNE_FRAMES];
static int16_t mChunks[2 * (TUNE_FRAMES + CHUNK)];

static uint32_t Crossings(uint32_t Note, uint32_t Side)
{
    const int16_t *First = &mAll[2 * Note * TUNE_NOTE_FRAMES + Side];
    uint32_t       Count = 0;

    for (uint32_t I = 1; I < TUNE_NOTE_FRAMES; I++) {
        Count += First[2 * (I - 1)] < 0 && First[2 * I] >= 0;
    }
    return Count;
}

int main(void)
{
    static const uint32_t Expected[TUNE_NOTES][2] = {
        { 1047, 0 }, { 1319, 0 }, { 1568, 0 }, { 0, 1047 }, { 0, 1319 }, { 0, 1568 }, { 1047, 1568 } };
    int32_t Peak = 0;

    assert(TuneFill(mAll, TUNE_FRAMES, 0) == TUNE_FRAMES);
    for (uint32_t I = 0; I < 2 * TUNE_FRAMES; I++) {
        Peak = abs(mAll[I]) > Peak ? abs(mAll[I]) : Peak;
        assert(I < 2 || abs(mAll[I] - mAll[I - 2]) <= MAX_STEP);
    }
    assert(Peak <= TUNE_PEAK && Peak > TUNE_PEAK * 9 / 10);
    for (uint32_t Note = 0; Note < TUNE_NOTES; Note++) {
        for (uint32_t Side = 0; Side < 2; Side++) {
            uint32_t Wanted = Expected[Note][Side] * 3 / 10;                // turns in 300 ms

            assert(abs((int)Crossings(Note, Side) - (int)Wanted) <= 1);
        }
    }

    memset(mChunks, 0x55, sizeof(mChunks));
    for (uint32_t Position = 0; Position < TUNE_FRAMES + CHUNK; Position += CHUNK) {
        assert(TuneFill(&mChunks[2 * Position], CHUNK, Position) == (Position < TUNE_FRAMES ? CHUNK : 0));
    }
    assert(memcmp(mAll, mChunks, sizeof(mAll)) == 0);
    for (uint32_t I = 2 * TUNE_FRAMES; I < 2 * (TUNE_FRAMES + CHUNK); I++) {
        assert(mChunks[I] == 0);
    }
    assert(TuneFill(mChunks, CHUNK, TUNE_FRAMES - 10) == 10 && TuneFill(mChunks, CHUNK, UINT32_MAX) == 0);
    puts("tunecore: ok");
    return 0;
}
