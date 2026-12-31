/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* headset - see headset.h */
#include "headset.h"
#include "handsfree.h"
#include "ring.h"
#include "worker.h"
#include "../munchuart/filelog.h"
#include "../munchuart/munchvoice.h"

#define STEP_MS        10U
#define STEP_FRAMES    80U                      // the same time in samples
#define GAP_MS         100U                     // without voice for this long, Windows gets silence instead
#define LOST_MS        1500U                    // and after this the link is opened again
#define LINGER_MS      1000U                    // a program that stops may go on at once
#define RETRY_MS       3000U

const PLAY_FORMAT HeadsetFormat = { 8000U, 1U, 60U };       // a voice packet holds 7.5 ms

static CALLBACK_FUNCTION VoiceArrived;

static WORKER           mWorker;
static RING             mPlay;
static RING             mRecord;
static PLAY_VOLUME      mFull = { { PLAY_FULL, PLAY_FULL }, { PLAY_FULL, PLAY_FULL } };    // Windows changes the volume
static PCALLBACK_OBJECT mVoice;
static PVOID            mRegistration;
static volatile LONG    mConnected;
static volatile LONG    mPackets;               // since the thread looked
static volatile LONG    mPeak;                  // of this link

// Only the thread uses these.
static ULONG64          mLastVoice;
static ULONG64          mLastWanted;
static ULONG64          mNextTry;
static ULONG64          mClock;                 // silence has been moved up to here
static ULONG            mTotal;                 // packets of this link

/* --- called by Windows --- */

void HeadsetPlayAttach(void *Ring, ULONG Size)
{
    RingAttach(&mPlay, Ring, Size);
    WorkerWake(&mWorker);
}

void HeadsetPlayDetach(const void *Ring)
{
    RingDetach(&mPlay, Ring);
}

void HeadsetPlayRewind(void)
{
    RingRewind(&mPlay);
}

ULONG HeadsetPlayPosition(void)
{
    return RingPosition(&mPlay);
}

void HeadsetRecordAttach(void *Ring, ULONG Size)
{
    RingAttach(&mRecord, Ring, Size);
    WorkerWake(&mWorker);
}

void HeadsetRecordDetach(const void *Ring)
{
    RingDetach(&mRecord, Ring);
}

void HeadsetRecordRewind(void)
{
    RingRewind(&mRecord);
}

ULONG HeadsetRecordPosition(void)
{
    return RingPosition(&mRecord);
}

bool HeadsetIsConnected(void)
{
    return ReadAcquire(&mConnected) != 0;
}

/* --- called by munchuart, for every voice packet --- */

_Use_decl_annotations_
static VOID VoiceArrived(PVOID Context, PVOID Argument1, PVOID Argument2)
{
    const MUNCH_VOICE *Voice = Argument1;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Argument2);
    if (Voice->Size != sizeof(*Voice)) {
        return;                                 // another version
    }
    (void)RingFetch(&mPlay, Voice->ToHeadset, Voice->Count, &mFull);
    (void)RingStore(&mRecord, Voice->FromHeadset, Voice->Count);
    WriteRelease(&mPeak, max(ReadAcquire(&mPeak), PlayPeak(Voice->FromHeadset, Voice->Count)));
    (void)InterlockedIncrement(&mPackets);
}

/* --- the thread --- */

static void TellWindows(void)
{
    LONG Connected = HandsfreeIsConnected() ? 1 : 0;

    if (InterlockedExchange(&mConnected, Connected) != Connected) {
        LogF("result: headset %s", Connected != 0 ? "CONNECTED" : "not connected");
        HeadsetJackChanged();
    }
}

static void OpenLink(void)
{
    WriteRelease(&mPeak, 0);
    mTotal = 0;
    if (!HandsfreeOpenLink()) {
        mNextTry = NowMs() + RETRY_MS;
    }
    mLastVoice = NowMs();
    mClock = mLastVoice;
}

static void CloseLink(void)
{
    if (HandsfreeLinkIsOpen()) {
        HandsfreeCloseLink();
        LogF("result: headset link ended, %lu packets, loudest %ld of 32767", mTotal, ReadAcquire(&mPeak));
    }
}

static void CountVoice(ULONG64 Now)
{
    LONG Packets = InterlockedExchange(&mPackets, 0);

    if (Packets != 0) {
        mTotal += (ULONG)Packets;
        mLastVoice = Now;
    }
}

static void UpdateLink(bool Wanted, ULONG64 Now)
{
    if (!HandsfreeLinkIsOpen()) {
        if (Wanted && Now >= mNextTry && HandsfreeIsConnected()) {
            OpenLink();
        }
    } else if (Now - mLastWanted > LINGER_MS) {
        CloseLink();
    } else if (Now - mLastVoice > LOST_MS) {
        LogF("headset: no voice arrives");
        CloseLink();
        mNextTry = NowMs() + RETRY_MS;
    }
}

// Programs must not hang because no voice arrives.
static void KeepTime(bool Wanted)
{
    static const int16_t Silence[STEP_FRAMES] = { 0 };
    int16_t              Unheard[STEP_FRAMES];
    ULONG64              Now = NowMs();

    if (!Wanted || (HandsfreeLinkIsOpen() && Now - mLastVoice < GAP_MS)) {
        mClock = Now;
        return;
    }
    for (; mClock + STEP_MS <= Now; mClock += STEP_MS) {
        (void)RingFetch(&mPlay, Unheard, STEP_FRAMES, &mFull);
        (void)RingStore(&mRecord, Silence, STEP_FRAMES);
    }
}

// Runs whenever something changes, and all the time while Windows plays or records.
static void Work(void)
{
    while (!WorkerIsStopping(&mWorker)) {
        ULONG64 Now = NowMs();
        bool    Wanted = RingIsAttached(&mPlay) || RingIsAttached(&mRecord);

        mLastWanted = Wanted ? Now : mLastWanted;
        CountVoice(Now);
        HandsfreeUpdate();
        TellWindows();
        UpdateLink(Wanted, Now);
        KeepTime(Wanted);
        if (!Wanted && !HandsfreeLinkIsOpen()) {
            return;
        }
        SleepMs(STEP_MS);
    }
    CloseLink();
    HandsfreeLetGo();
    TellWindows();
}

/* --- start and stop --- */

NTSTATUS HeadsetOpen(PDRIVER_OBJECT Driver)
{
    NTSTATUS Status;

    mConnected = 0;
    mNextTry = 0;
    RingInit(&mPlay, &HeadsetFormat);
    RingInit(&mRecord, &HeadsetFormat);
    Status = MunchVoiceOpen(&mVoice);
    if (!NT_SUCCESS(Status)) {
        mVoice = NULL;
        return Status;
    }
    mRegistration = ExRegisterCallback(mVoice, VoiceArrived, NULL);
    if (mRegistration == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Status = WorkerOpen(&mWorker, Work);
    if (NT_SUCCESS(Status)) {
        Status = HandsfreeOpen(Driver, &mWorker);
    }
    if (NT_SUCCESS(Status)) {
        WorkerWake(&mWorker);
    }
    return Status;
}

void HeadsetClose(void)
{
    WorkerClose(&mWorker);
    HandsfreeClose();
    if (mRegistration != NULL) {
        ExUnregisterCallback(mRegistration);    // waits until VoiceArrived has returned
        mRegistration = NULL;
    }
    if (mVoice != NULL) {
        ObDereferenceObject(mVoice);
        mVoice = NULL;
    }
}

void HeadsetPower(bool On)
{
    WorkerPower(&mWorker, On);
}
