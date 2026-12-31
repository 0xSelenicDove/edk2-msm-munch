/* Host test of playcore.c */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "playcore.h"

#define FRAMES  1000U
#define SIZE    (FRAMES * PLAY_FRAME_BYTES)

static int16_t mRing[2 * FRAMES];
static const PLAY_FORMAT Stereo = { 48000, 2, 480 };
static const PLAY_FORMAT Headset = { 8000, 1, 60 };

static void TestGain(void)
{
    int32_t Last = PLAY_FULL;

    assert(PlayGain(0) == PLAY_FULL && PlayGain(20 * PLAY_DB) == PLAY_FULL && PlayGain(INT32_MAX) == PLAY_FULL);
    assert(PlayGain(PLAY_LOWEST_DB) == 0 && PlayGain(INT32_MIN) == 0);
    for (int32_t Db = 0; Db > PLAY_LOWEST_DB; Db -= PLAY_DB / 4) {
        int32_t Gain = PlayGain(Db);
        double  Exact = PLAY_FULL * pow(10, (double)Db / PLAY_DB / 20);

        assert(Gain <= Last && fabs(Gain - Exact) <= 1 + Exact * 0.002);
        Last = Gain;
    }
}

static void TestCopy(void)
{
    PLAY_VOLUME Full = { { PLAY_FULL, PLAY_FULL }, { PLAY_FULL, PLAY_FULL } };
    PLAY_VOLUME Left = { { PLAY_FULL / 2, 0 }, { PLAY_FULL / 2, 0 } };
    int16_t     Out[2 * 480];
    uint32_t    Offset = 0;

    for (uint32_t I = 0; I < 2 * FRAMES; I++) mRing[I] = (int16_t)(I * 31U - 32768U);
    mRing[0] = INT16_MIN;
    mRing[1] = INT16_MAX;
    for (uint32_t Round = 0; Round < 100; Round++) {                    // 480 does not divide 1000: every way to wrap
        uint32_t Next = PlayCopy(Out, 480, mRing, SIZE, Offset, &Full, 2);

        for (uint32_t I = 0; I < 2 * 480; I++) assert(Out[I] == mRing[(Offset / 2 + I) % (2 * FRAMES)]);
        assert(Next == (Offset + 1920) % SIZE);
        Offset = Next;
    }
    assert(PlayCopy(Out, 480, mRing, SIZE, 0, &Left, 2) == 1920);
    for (uint32_t I = 0; I < 480; I++) assert(Out[2 * I] == mRing[2 * I] / 2 && Out[2 * I + 1] == 0);
}

static void TestRamp(void)
{
    PLAY_VOLUME Volume = { { PLAY_FULL, 0 }, { 0, PLAY_FULL } };
    int16_t     Out[2 * 480];

    for (uint32_t I = 0; I < 2 * FRAMES; I++) mRing[I] = 32000;
    (void)PlayCopy(Out, 480, mRing, SIZE, 0, &Volume, 2);
    for (uint32_t I = 1; I < 480; I++) {
        assert(Out[2 * I] >= Out[2 * I - 2] && Out[2 * I] - Out[2 * I - 2] <= 70);
        assert(Out[2 * I + 1] <= Out[2 * I - 1] && Out[2 * I - 1] - Out[2 * I + 1] <= 70);
    }
    assert(Out[0] < 100 && Out[1] > 31000 && Volume.Now[0] == PLAY_FULL && Volume.Now[1] == 0);
}

static void TestStore(void)
{
    int16_t  Mono[480];
    uint32_t Offset = 0;

    for (uint32_t I = 0; I < 480; I++) Mono[I] = (int16_t)(I * 7U - 900U);
    for (uint32_t Round = 0; Round < 100; Round++) {
        uint32_t Next = PlayStore(mRing, SIZE, Offset, Mono, 480, 2);

        for (uint32_t I = 0; I < 480; I++) {
            uint32_t Frame = (Offset / 4 + I) % FRAMES;

            assert(mRing[2 * Frame] == Mono[I] && mRing[2 * Frame + 1] == Mono[I]);
        }
        assert(Next == (Offset + 1920) % SIZE);
        Offset = Next;
    }
    assert(PlayPeak(Mono, 480) == 479 * 7 - 900 && PlayPeak(Mono, 1) == 900 && PlayPeak(Mono, 0) == 0);
    Mono[3] = INT16_MIN;
    assert(PlayPeak(Mono, 480) == 32768);
}

static void TestPosition(void)
{
    uint64_t Last = 0;

    assert(PlayPosition(0, &Stereo, 0) == 0 && PlayPosition(0, &Stereo, 99999999) == 0);
    assert(PlayPosition(1920, &Stereo, 0) == 0 && PlayPosition(1920, &Stereo, 50000) == 960);
    assert(PlayPosition(1920, &Stereo, 100000) == 1920 && PlayPosition(1920, &Stereo, UINT64_MAX) == 1920);
    for (uint32_t Block = 1; Block < 50; Block++) {                     // blocks come 3 ms early or late
        uint64_t Length = Block % 2 ? 70000 : 130000;

        for (uint64_t Elapsed = 0; Elapsed < Length; Elapsed += 1000) {
            uint64_t Now = PlayPosition(1920ULL * Block, &Stereo, Elapsed);

            assert(Now >= Last && Now <= 1920ULL * Block && Now % 4 == 0);
            Last = Now;
        }
    }
}

static void TestHeadset(void)
{
    PLAY_VOLUME Full = { { PLAY_FULL, PLAY_FULL }, { PLAY_FULL, PLAY_FULL } };
    int16_t     Ring[640], In[60], Out[60];
    uint32_t    Offset = 0, Next;

    assert(PlayFrameBytes(&Stereo) == 4 && PlayFrameBytes(&Headset) == 2);
    for (uint32_t Round = 0; Round < 100; Round++) {                    // 60 does not divide 640
        for (uint32_t I = 0; I < 60; I++) In[I] = (int16_t)(Round * 60 + I);
        Next = PlayStore(Ring, sizeof(Ring), Offset, In, 60, 1);
        assert(Next == (Offset + 120) % sizeof(Ring) && PlayCopy(Out, 60, Ring, sizeof(Ring), Offset, &Full, 1) == Next);
        assert(memcmp(In, Out, sizeof(In)) == 0);
        Offset = Next;
    }
    assert(PlayPosition(0, &Headset, 99999) == 0 && PlayPosition(120, &Headset, 0) == 0);
    assert(PlayPosition(240, &Headset, 37500) == 180 && PlayPosition(240, &Headset, 75000) == 240);
    assert(PlayPosition(240, &Headset, UINT64_MAX) == 240);
}

int main(void)
{
    TestGain();
    TestCopy();
    TestRamp();
    TestStore();
    TestPosition();
    TestHeadset();
    puts("playcore: ok");
    return 0;
}
