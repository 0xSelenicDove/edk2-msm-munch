/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* recording - see recording.h */
#include "recording.h"
#include "capture.h"
#include "guard.h"
#include "hardware.h"
#include "microphone.h"
#include "ring.h"
#include "worker.h"
#include "../munchuart/filelog.h"

#define BLOCK_MS         10U
#define SETTLE_BLOCKS    30U                    // the microphone stays muted for 300 ms
#define PROVEN_BLOCKS    200U                   // 2 s of sound: the start did not crash the phone
#define MAX_FAILURES     3U

C_ASSERT(CAPTURE_BLOCK_FRAMES == RING_BLOCK_FRAMES);

static WORKER mWorker;
static RING   mRing;

// Only the thread uses these.
static ULONG  mFailures;
static ULONG  mBlocks;
static LONG   mPeak;
static bool   mProven;

/* --- called by Windows --- */

void RecordingAttach(void *Ring, ULONG Size)
{
    RingAttach(&mRing, Ring, Size);
    WorkerWake(&mWorker);
}

void RecordingDetach(const void *Ring)
{
    RingDetach(&mRing, Ring);
}

void RecordingRewind(void)
{
    RingRewind(&mRing);
}

ULONG RecordingPosition(void)
{
    return RingPosition(&mRing);
}

/* --- the thread --- */

static bool Take(const int16_t *Samples, uint32_t Count)
{
    if (WorkerIsStopping(&mWorker) || !RingStore(&mRing, Samples, Count)) {
        return false;
    }
    mPeak = max(mPeak, PlayPeak(Samples, Count));
    mBlocks++;
    if (mBlocks == SETTLE_BLOCKS) {
        MicrophoneUnmute();
    }
    if (!mProven && mBlocks >= PROVEN_BLOCKS) {
        mProven = true;
        GuardDisarm();
    }
    return true;
}

static bool RecordWithHardware(void)
{
    bool Ok;

    if (!HardwareTake()) {
        return false;
    }
    Ok = MicrophoneOpen() && CaptureStart();
    LogF("result: microphone %s", Ok ? "ON" : "did not start");
    Ok = Ok && CaptureRun(Take);
    CaptureStop();
    MicrophoneClose();
    LogF("result: microphone OFF, %lu blocks, loudest %ld of 32767", mBlocks, mPeak);
    HardwareReturn(!Ok);
    return Ok;
}

static bool RecordOnce(void)
{
    bool Ok;

    if (!mProven) {
        GuardArm();
    }
    mBlocks = 0;
    mPeak = 0;
    Ok = RecordWithHardware();
    if (!mProven) {
        GuardDisarm();                          // it may not work, but it did not crash
    }
    return Ok;
}

static void RecordSilence(void)
{
    static const int16_t Silence[RING_BLOCK_FRAMES] = { 0 };
    ULONG64              Next = NowMs();

    LogF("result: the microphone failed %lu times, silence until the driver restarts", mFailures);
    while (!WorkerIsStopping(&mWorker) && RingIsAttached(&mRing)) {
        while (Next <= NowMs()) {
            (void)RingStore(&mRing, Silence, RING_BLOCK_FRAMES);
            Next += BLOCK_MS;
        }
        SleepMs(BLOCK_MS);
    }
}

static void RecordWhileAttached(void)
{
    while (!WorkerIsStopping(&mWorker) && RingIsAttached(&mRing)) {
        if (mFailures >= MAX_FAILURES) {
            RecordSilence();
        } else {
            mFailures = RecordOnce() ? 0 : mFailures + 1U;
        }
    }
    if (WorkerIsStopping(&mWorker)) {
        mFailures = 0;                          // the audio processor starts afresh after this
    }
}

/* --- start and stop --- */

NTSTATUS RecordingOpen(void)
{
    mFailures = 0;
    mProven = false;
    RingInit(&mRing, &RingBuiltInFormat);
    return WorkerOpen(&mWorker, RecordWhileAttached);
}

void RecordingClose(void)
{
    WorkerClose(&mWorker);
}

void RecordingPower(bool On)
{
    WorkerPower(&mWorker, On);
}
