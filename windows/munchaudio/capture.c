/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* capture - see capture.h.  Order of the steps: Linux q6asm-dai.c */
#include "capture.h"
#include "adsp.h"
#include "soundmemory.h"
#include "streamcore.h"
#include "../munchuart/filelog.h"

#define BLOCKS          8U
#define BLOCK_BYTES     (CAPTURE_BLOCK_FRAMES * 2U)
#define BLOCK_DISTANCE  PAGE_SIZE               // the audio processor wants aligned blocks
#define BUFFER_SIZE     (BLOCKS * BLOCK_DISTANCE)
#define STALL_MS        1000U
#define POLL_MS         2U
#define TIMER_100NS     10000U                  // 1 ms

static SOUND_MEMORY mMemory;
static ULONG        mHandle;
static ULONG        mDevice;
static bool         mMapped;
static bool         mDeviceOpen;
static bool         mStreamOpen;
// Changed by whichever thread polls the audio processor.
static volatile LONG mFull;                     // blocks with sound in them, one bit each
static volatile LONG mFailed;

static void BlockDone(ULONG Number, const APR_REPLY *Reply)
{
    if (Number >= BLOCKS) {
        return;
    }
    // status, address, address, handle, bytes, offset
    if (Reply->Opcode == STREAM_READ_DONE && Reply->Words[0] == 0 && Reply->Words[4] == BLOCK_BYTES &&
        Reply->Words[5] == 0) {
        (void)InterlockedOr(&mFull, 1L << Number);
        return;
    }
    if (mFailed == 0) {
        LogF("capture: block %lu FAILED (answer 0x%08x: 0x%x 0x%x 0x%x 0x%x 0x%x 0x%x)", Number, Reply->Opcode,
             Reply->Words[0], Reply->Words[1], Reply->Words[2], Reply->Words[3], Reply->Words[4], Reply->Words[5]);
    }
    (void)InterlockedIncrement(&mFailed);
}

// While the stream closes, the audio processor hands the blocks back empty.
static void BlockReturned(ULONG Number, const APR_REPLY *Reply)
{
    UNREFERENCED_PARAMETER(Number);
    UNREFERENCED_PARAMETER(Reply);
}

static bool Request(ULONG Block)
{
    APR_MESSAGE Message = RecordRead(mMemory.Address + Block * BLOCK_DISTANCE, mHandle, BLOCK_BYTES, Block);

    (void)InterlockedAnd(&mFull, ~(1L << Block));
    return AdspPost(ADSP_RECORD, &Message, Block);
}

static bool RequestAll(void)
{
    ULONG I;

    for (I = 0; I < BLOCKS; I++) {
        if (!Request(I)) {
            return false;
        }
    }
    return true;
}

bool CaptureStart(void)
{
    static APR_REPLY Reply;

    mFull = 0;
    mFailed = 0;
    AdspListen(ADSP_RECORD, BlockDone);
    if (!SoundMemoryAllocate(&mMemory, BUFFER_SIZE) || !SoundMemoryAllow(&mMemory)) {
        return false;
    }
    mMapped = AdspRequest("capture memory", StreamMap(mMemory.Address, BUFFER_SIZE), STREAM_MAPPED, &Reply);
    mHandle = Reply.Words[0];
    if (!mMapped) {
        return false;
    }
    mDeviceOpen = AdspRequest("capture device", RecordOpenDevice(), STREAM_DEVICE_OPENED, &Reply) &&
                  Reply.Words[0] == 0;
    mDevice = Reply.Words[1] & 0xFFFF;
    if (!mDeviceOpen) {
        return false;
    }
    mStreamOpen = AdspRequest("capture open", RecordOpen(), 0, NULL);
    return mStreamOpen && AdspRequest("capture route", RecordRoute(mDevice), 0, NULL) &&
           AdspRequest("capture format", RecordFormat(), 0, NULL) && RequestAll() &&
           AdspRequest("capture run", RecordRun(), 0, NULL);
}

static bool Record(CAPTURE_TAKE *Take)
{
    ULONG64 LastBlock = NowMs();
    ULONG   Next = 0;
    ULONG   Count = 0;
    bool    More = true;
    bool    Ok = true;

    while (Ok && More) {
        Ok = AdspPoll() && mFailed == 0;
        while (Ok && More && (mFull & (1L << Next)) != 0) {
            __dsb(_ARM64_BARRIER_SY);
            More = Take((const int16_t *)(mMemory.Buffer + Next * BLOCK_DISTANCE), CAPTURE_BLOCK_FRAMES);
            Ok = Request(Next);
            Next = (Next + 1) % BLOCKS;
            Count++;
            LastBlock = NowMs();
        }
        if (NowMs() - LastBlock > STALL_MS) {
            LogF("capture: STALLED, no sound data");
            Ok = false;
        }
        SleepMs(POLL_MS);
    }
    LogF("result: recording %s, %lu blocks, %ld failed", Ok ? "DONE" : "STOPPED EARLY", Count, mFailed);
    SoundMemoryLogFaults();
    return Ok;
}

bool CaptureRun(CAPTURE_TAKE *Take)
{
    bool Ok;

    (void)ExSetTimerResolution(TIMER_100NS, TRUE);
    Ok = Record(Take);
    (void)ExSetTimerResolution(0, FALSE);
    return Ok;
}

void CaptureStop(void)
{
    AdspListen(ADSP_RECORD, BlockReturned);
    if (mStreamOpen) {
        (void)AdspRequest("capture close", RecordClose(), 0, NULL);
    }
    if (mDeviceOpen) {
        (void)AdspRequest("capture device close", StreamCloseDevice(mDevice), 0, NULL);
    }
    if (mMapped) {
        (void)AdspRequest("capture memory release", StreamUnmap(mHandle), 0, NULL);
    }
    mStreamOpen = false;
    mDeviceOpen = false;
    mMapped = false;
    AdspListen(ADSP_RECORD, NULL);
    SoundMemoryBlock(&mMemory);
}

void CaptureFree(void)
{
    SoundMemoryFree(&mMemory);
}
