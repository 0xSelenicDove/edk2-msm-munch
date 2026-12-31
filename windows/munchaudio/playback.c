/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* playback - see playback.h */
#include "playback.h"
#include "guard.h"
#include "hardware.h"
#include "ring.h"
#include "speakers.h"
#include "stream.h"
#include "worker.h"
#include "../munchuart/filelog.h"

#define BLOCK_MS           10U
#define LINGER_BLOCKS      300U                 // 3 s of silence before the speakers go off
#define PROVEN_CHECKS      8U                   // 2 s of sound: the start did not crash the phone
#define MAX_FAILURES       3U
#define DEFAULT_VOLUME     (-20 * PLAY_DB)      // until Windows sets its own

C_ASSERT(STREAM_BLOCK_FRAMES == RING_BLOCK_FRAMES);

static WORKER      mWorker;
static RING        mRing;

// Only the thread uses these.
static ULONG       mFailures;
static ULONG       mSilentBlocks;
static ULONG       mBlocksBeforeSound;
static ULONG       mChecks;
static bool        mProven;

// Shared with Windows' calls, under the ring's lock.
static PLAY_VOLUME mVolume;
static LONG        mDecibels[PLAY_CHANNELS] = { DEFAULT_VOLUME, DEFAULT_VOLUME };
static bool        mMuted;

/* --- called by Windows --- */

// The caller holds the lock.
static void UpdateVolume(void)
{
    ULONG I;

    for (I = 0; I < PLAY_CHANNELS; I++) {
        mVolume.Target[I] = mMuted ? 0 : PlayGain(mDecibels[I]);
    }
}

void PlaybackAttach(void *Ring, ULONG Size)
{
    KIRQL Irql;
    ULONG I;

    KeAcquireSpinLock(&mRing.Lock, &Irql);
    for (I = 0; I < PLAY_CHANNELS; I++) {
        mVolume.Now[I] = 0;                     // fade in
    }
    KeReleaseSpinLock(&mRing.Lock, Irql);
    RingAttach(&mRing, Ring, Size);
    WorkerWake(&mWorker);
}

void PlaybackDetach(const void *Ring)
{
    RingDetach(&mRing, Ring);
}

void PlaybackRewind(void)
{
    RingRewind(&mRing);
}

ULONG PlaybackPosition(void)
{
    return RingPosition(&mRing);
}

LONG PlaybackVolume(ULONG Channel)
{
    return mDecibels[Channel % PLAY_CHANNELS];
}

void PlaybackSetVolume(ULONG Channel, LONG Decibels)
{
    KIRQL Irql;

    KeAcquireSpinLock(&mRing.Lock, &Irql);
    mDecibels[Channel % PLAY_CHANNELS] = max(min(Decibels, 0), PLAY_LOWEST_DB);
    UpdateVolume();
    KeReleaseSpinLock(&mRing.Lock, Irql);
}

bool PlaybackIsMuted(void)
{
    return mMuted;
}

void PlaybackMute(bool Muted)
{
    KIRQL Irql;

    KeAcquireSpinLock(&mRing.Lock, &Irql);
    mMuted = Muted;
    UpdateVolume();
    KeReleaseSpinLock(&mRing.Lock, Irql);
}

/* --- the thread --- */

// The next block for the audio processor: sound, or silence while there is none.  0 switches the speakers off.
static uint32_t FillBlock(int16_t *Samples, uint32_t Count, uint32_t Position)
{
    bool Sound = false;

    UNREFERENCED_PARAMETER(Position);
    if (WorkerIsStopping(&mWorker)) {
        return 0;
    }
    if (mBlocksBeforeSound != 0) {
        // The first blocks are fetched all at once, before Windows has written that much.
        mBlocksBeforeSound--;
    } else {
        Sound = RingFetch(&mRing, Samples, Count, &mVolume);
        mSilentBlocks = Sound ? 0 : mSilentBlocks + 1;
    }
    if (!Sound) {
        RtlZeroMemory(Samples, (SIZE_T)Count * PLAY_FRAME_BYTES);
    }
    return mSilentBlocks > LINGER_BLOCKS ? 0 : Count;
}

static bool CheckSpeakers(void)
{
    mChecks++;
    if (!mProven && mChecks >= PROVEN_CHECKS) {
        mProven = true;
        GuardDisarm();
    }
    return SpeakersHealthy();
}

static bool PlayWithHardware(void)
{
    bool Ok;

    if (!HardwareTake()) {
        return false;
    }
    Ok = SpeakersOpen() && StreamStart() && SpeakersOn();
    LogF("result: speakers %s", Ok ? "ON" : "did not start");
    Ok = Ok && StreamPlay(FillBlock, CheckSpeakers);
    SpeakersOff();
    StreamStop();
    SpeakersClose();
    HardwareReturn(!Ok);
    return Ok;
}

static bool PlayOnce(void)
{
    bool Ok;

    if (!mProven) {
        GuardArm();
    }
    mBlocksBeforeSound = STREAM_BLOCKS;
    mSilentBlocks = 0;
    mChecks = 0;
    Ok = PlayWithHardware();
    if (!mProven) {
        GuardDisarm();                          // it may not work, but it did not crash
    }
    return Ok;
}

// Without speakers: take the sound at the right speed and drop it.
static void PlayToNobody(void)
{
    static int16_t Dropped[STREAM_BLOCK_FRAMES * PLAY_CHANNELS];
    ULONG64        Next = NowMs();

    LogF("result: the speakers failed %lu times, sound goes nowhere until the driver restarts", mFailures);
    mBlocksBeforeSound = 0;
    mSilentBlocks = 0;
    while (!WorkerIsStopping(&mWorker) && RingIsAttached(&mRing)) {
        while (Next <= NowMs()) {
            (void)FillBlock(Dropped, STREAM_BLOCK_FRAMES, 0);
            Next += BLOCK_MS;
        }
        SleepMs(BLOCK_MS);
    }
}

static void PlayWhileAttached(void)
{
    while (!WorkerIsStopping(&mWorker) && RingIsAttached(&mRing)) {
        if (mFailures >= MAX_FAILURES) {
            PlayToNobody();
        } else {
            mFailures = PlayOnce() ? 0 : mFailures + 1U;
        }
    }
    if (WorkerIsStopping(&mWorker)) {
        mFailures = 0;                          // the audio processor starts afresh after this
    }
}

/* --- start and stop --- */

NTSTATUS PlaybackOpen(void)
{
    mFailures = 0;
    mProven = false;
    RingInit(&mRing, &RingBuiltInFormat);
    UpdateVolume();
    return WorkerOpen(&mWorker, PlayWhileAttached);
}

void PlaybackClose(void)
{
    WorkerClose(&mWorker);
}

void PlaybackPower(bool On)
{
    WorkerPower(&mWorker, On);
}
