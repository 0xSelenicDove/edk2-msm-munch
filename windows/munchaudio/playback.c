/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* playback - see playback.h */
#include "playback.h"
#include "adsp.h"
#include "guard.h"
#include "micprobe.h"
#include "playcore.h"
#include "speakers.h"
#include "stream.h"
#include "../munchuart/filelog.h"

#define FIRMWARE_FOLDER    L"\\SystemRoot\\System32\\drivers\\munch-audio"
#define BLOCK_MS           10U
#define BLOCK_BYTES        (STREAM_BLOCK_FRAMES * PLAY_FRAME_BYTES)
#define LINGER_BLOCKS      300U                 // 3 s of silence before the speakers go off
#define PROVEN_CHECKS      8U                   // 2 s of sound: the start did not crash the phone
#define MAX_FAILURES       3U
#define DEFAULT_VOLUME     (-20 * PLAY_DB)      // until Windows sets its own

static PETHREAD      mThread;
static KEVENT        mWake;
static KEVENT        mHardwareOff;
static volatile LONG mQuit;
static volatile LONG mPowerOff;

// Only the thread uses these.
static bool          mAdspOn;
static ULONG         mFailures;
static ULONG         mSilentBlocks;
static ULONG         mBlocksBeforeSound;
static ULONG         mChecks;
static bool          mProven;

// Shared with Windows' calls, under the lock.
static KSPIN_LOCK    mLock;
static const int16_t *mRing;
static ULONG         mRingSize;
static ULONG         mOffset;
static ULONG64       mRead;                      // bytes since the start of the stream
static ULONG64       mReadTime;
static PLAY_VOLUME   mVolume;
static LONG          mDecibels[PLAY_CHANNELS] = { DEFAULT_VOLUME, DEFAULT_VOLUME };
static bool          mMuted;

/* --- called by Windows --- */

static ULONG64 Now(void)
{
    ULONG64 Counter;

    return KeQueryInterruptTimePrecise(&Counter);
}

// The caller holds the lock.
static void UpdateVolume(void)
{
    ULONG I;

    for (I = 0; I < PLAY_CHANNELS; I++) {
        mVolume.Target[I] = mMuted ? 0 : PlayGain(mDecibels[I]);
    }
}

void PlaybackAttach(const void *Ring, ULONG Size)
{
    KIRQL Irql;
    ULONG I;

    KeAcquireSpinLock(&mLock, &Irql);
    mRing = Ring;
    mRingSize = Size;
    mOffset = (ULONG)(mRead % Size);
    for (I = 0; I < PLAY_CHANNELS; I++) {
        mVolume.Now[I] = 0;                     // fade in
    }
    KeReleaseSpinLock(&mLock, Irql);
    (void)KeSetEvent(&mWake, IO_NO_INCREMENT, FALSE);
}

void PlaybackDetach(const void *Ring)
{
    KIRQL Irql;

    KeAcquireSpinLock(&mLock, &Irql);
    if (mRing == Ring) {
        mRing = NULL;
    }
    KeReleaseSpinLock(&mLock, Irql);
}

void PlaybackRewind(void)
{
    KIRQL Irql;

    KeAcquireSpinLock(&mLock, &Irql);
    mOffset = 0;
    mRead = 0;
    KeReleaseSpinLock(&mLock, Irql);
}

ULONG PlaybackPosition(void)
{
    KIRQL   Irql;
    ULONG64 Position;
    ULONG   Offset;

    KeAcquireSpinLock(&mLock, &Irql);
    // Paused: everything that was read has been played.
    Position = mRing != NULL ? PlayPosition(mRead, BLOCK_BYTES, Now() - mReadTime) : mRead;
    Offset = mRingSize != 0 ? (ULONG)(Position % mRingSize) : 0;
    KeReleaseSpinLock(&mLock, Irql);
    return Offset;
}

LONG PlaybackVolume(ULONG Channel)
{
    return mDecibels[Channel % PLAY_CHANNELS];
}

void PlaybackSetVolume(ULONG Channel, LONG Decibels)
{
    KIRQL Irql;

    KeAcquireSpinLock(&mLock, &Irql);
    mDecibels[Channel % PLAY_CHANNELS] = max(min(Decibels, 0), PLAY_LOWEST_DB);
    UpdateVolume();
    KeReleaseSpinLock(&mLock, Irql);
}

bool PlaybackIsMuted(void)
{
    return mMuted;
}

void PlaybackMute(bool Muted)
{
    KIRQL Irql;

    KeAcquireSpinLock(&mLock, &Irql);
    mMuted = Muted;
    UpdateVolume();
    KeReleaseSpinLock(&mLock, Irql);
}

/* --- the thread --- */

static bool IsStopping(void)
{
    return ReadAcquire(&mQuit) != 0 || ReadAcquire(&mPowerOff) != 0;
}

static bool IsAttached(void)
{
    KIRQL Irql;
    bool  Attached;

    KeAcquireSpinLock(&mLock, &Irql);
    Attached = mRing != NULL;
    KeReleaseSpinLock(&mLock, Irql);
    return Attached;
}

// The next block for the audio processor: sound, or silence while there is none.  0 switches the speakers off.
static uint32_t FillBlock(int16_t *Samples, uint32_t Count, uint32_t Position)
{
    KIRQL Irql;
    bool  Sound = false;

    UNREFERENCED_PARAMETER(Position);
    if (IsStopping()) {
        return 0;
    }
    if (mBlocksBeforeSound != 0) {
        // The first blocks are fetched all at once, before Windows has written that much.
        mBlocksBeforeSound--;
    } else {
        KeAcquireSpinLock(&mLock, &Irql);
        Sound = mRing != NULL;
        if (Sound) {
            mOffset = PlayCopy(Samples, Count, mRing, mRingSize, mOffset, &mVolume);
            mRead += (ULONG64)Count * PLAY_FRAME_BYTES;
            mReadTime = Now();
        }
        KeReleaseSpinLock(&mLock, Irql);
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

static void HardwareOff(void)
{
    if (mAdspOn) {
        AdspStop();
        StreamFree();
        mAdspOn = false;
    }
}

static bool HardwareOn(void)
{
    if (mAdspOn) {
        return true;
    }
    mAdspOn = true;                             // it has to be stopped after a failure, too
    if (AdspStart(FIRMWARE_FOLDER) && AdspWaitForServices()) {
        LogF("result: audio processor READY");
        return true;
    }
    LogF("result: audio processor DID NOT START");
    HardwareOff();
    return false;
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
    Ok = HardwareOn() && SpeakersOpen() && StreamStart() && SpeakersOn();
    LogF("result: speakers %s", Ok ? "ON" : "did not start");
    Ok = Ok && StreamPlay(FillBlock, CheckSpeakers);
    SpeakersOff();
    if (mAdspOn) {
        StreamStop();
        SpeakersClose();
    }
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
    while (IsAttached() && !IsStopping()) {
        while (Next <= NowMs()) {
            (void)FillBlock(Dropped, STREAM_BLOCK_FRAMES, 0);
            Next += BLOCK_MS;
        }
        SleepMs(BLOCK_MS);
    }
}

static void PlayWhileAttached(void)
{
    while (IsAttached() && !IsStopping()) {
        if (mFailures >= MAX_FAILURES) {
            PlayToNobody();
        } else if (PlayOnce()) {
            mFailures = 0;
        } else {
            mFailures++;
            HardwareOff();                      // the next try starts from the beginning
        }
    }
}

static KSTART_ROUTINE PlaybackThread;

_Use_decl_annotations_
static VOID PlaybackThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    (void)KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    while (ReadAcquire(&mQuit) == 0) {
        (void)KeWaitForSingleObject(&mWake, Executive, KernelMode, FALSE, NULL);
        PlayWhileAttached();
        if (ReadAcquire(&mPowerOff) != 0) {
            HardwareOff();
            mFailures = 0;
            (void)KeSetEvent(&mHardwareOff, IO_NO_INCREMENT, FALSE);
        }
    }
    HardwareOff();
    (void)PsTerminateSystemThread(STATUS_SUCCESS);
}

/* --- start and stop --- */

static NTSTATUS StartThread(void)
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE            Thread;
    NTSTATUS          Status;

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, SYNCHRONIZE, &Attributes, NULL, NULL, PlaybackThread, NULL);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    // Cannot fail: the handle is ours, valid and has the right access.
    NT_VERIFY(NT_SUCCESS(ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&mThread,
                                                   NULL)));
    (void)ZwClose(Thread);
    return STATUS_SUCCESS;
}

NTSTATUS PlaybackOpen(void)
{
    NTSTATUS Status;

    if (mThread != NULL) {
        return STATUS_SUCCESS;
    }
    if (GuardIsArmed()) {
        LogF("result: NOT STARTED, because the last start did not finish.  See README.md");
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    KeInitializeSpinLock(&mLock);
    KeInitializeEvent(&mWake, SynchronizationEvent, FALSE);
    KeInitializeEvent(&mHardwareOff, SynchronizationEvent, FALSE);
    mQuit = 0;
    mPowerOff = 0;
    mFailures = 0;
    mProven = false;
    mRing = NULL;
    UpdateVolume();

    GuardArm();
    Status = HardwareOn() ? STATUS_SUCCESS : STATUS_DEVICE_HARDWARE_ERROR;
    if (NT_SUCCESS(Status)) {
        if (GuardTakeMicTest()) {
            MicProbe();                         // here, because the thread does not use the audio processor yet
        }
        Status = StartThread();
    }
    if (!NT_SUCCESS(Status)) {
        HardwareOff();
    }
    GuardDisarm();
    return Status;
}

void PlaybackClose(void)
{
    if (mThread == NULL) {
        return;
    }
    WriteRelease(&mQuit, 1);
    (void)KeSetEvent(&mWake, IO_NO_INCREMENT, FALSE);
    (void)KeWaitForSingleObject(mThread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(mThread);
    mThread = NULL;
}

void PlaybackPower(bool On)
{
    if (mThread == NULL || On == (ReadAcquire(&mPowerOff) == 0)) {
        return;
    }
    KeClearEvent(&mHardwareOff);                // may be left over from an earlier time
    WriteRelease(&mPowerOff, On ? 0 : 1);
    (void)KeSetEvent(&mWake, IO_NO_INCREMENT, FALSE);
    if (!On) {
        (void)KeWaitForSingleObject(&mHardwareOff, Executive, KernelMode, FALSE, NULL);
    }
}
