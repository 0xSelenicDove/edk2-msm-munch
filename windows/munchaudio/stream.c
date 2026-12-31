/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * stream - see stream.h
 *
 * Order of the steps: Linux q6asm-dai.c and lgs3137's elish-audio, which runs on the same chip.
 */
#include "stream.h"
#include "adsp.h"
#include "soundmemory.h"
#include "streamcore.h"
#include "../munchuart/filelog.h"

#define BLOCKS              STREAM_BLOCKS
#define BLOCK_BYTES         (STREAM_BLOCK_FRAMES * 4U)
#define BLOCK_DISTANCE      PAGE_SIZE           // the audio processor wants aligned blocks
#define BUFFER_SIZE         (BLOCKS * BLOCK_DISTANCE)
#define ALL_BLOCKS          ((1L << BLOCKS) - 1L)
#define STALL_MS            500U
#define CHECK_MS            250U
#define POLL_MS             2U
#define TIMER_100NS         10000U              // 1 ms; the usual 15.6 ms would eat most of the reserve

static SOUND_MEMORY mMemory;
static ULONG        mHandle;
static ULONG        mDevice;
static bool         mMapped;
static bool         mDeviceOpen;
static bool         mStreamOpen;
// Changed by whichever thread polls the audio processor.
static volatile LONG mFree;                     // blocks that are ours, one bit each
static volatile LONG mFailed;

static void BlockDone(ULONG Number, const APR_REPLY *Reply)
{
    if (Number >= BLOCKS) {
        return;
    }
    (void)InterlockedOr(&mFree, 1L << Number);
    if (Reply->Opcode == STREAM_WRITE_DONE && Reply->Words[3] == 0) {
        return;
    }
    if (mFailed == 0) {
        LogF("stream: block %lu FAILED (answer 0x%08x, 0x%x, 0x%x)", Number, Reply->Opcode, Reply->Words[1],
             Reply->Words[3]);
    }
    (void)InterlockedIncrement(&mFailed);
}

bool StreamStart(void)
{
    static APR_REPLY Reply;

    mFailed = 0;
    mFree = ALL_BLOCKS;
    AdspListen(ADSP_PLAY, BlockDone);
    if (!SoundMemoryAllocate(&mMemory, BUFFER_SIZE) || !SoundMemoryAllow(&mMemory)) {
        return false;
    }
    mMapped = AdspRequest("stream memory", StreamMap(mMemory.Address, BUFFER_SIZE), STREAM_MAPPED, &Reply);
    mHandle = Reply.Words[0];
    if (!mMapped) {
        return false;
    }
    mDeviceOpen = AdspRequest("stream device", StreamOpenDevice(), STREAM_DEVICE_OPENED, &Reply) && Reply.Words[0] == 0;
    mDevice = Reply.Words[1] & 0xFFFF;
    if (!mDeviceOpen) {
        return false;
    }
    mStreamOpen = AdspRequest("stream open", StreamOpen(), 0, NULL);
    return mStreamOpen && AdspRequest("stream route", StreamRoute(mDevice), 0, NULL) &&
           AdspRequest("stream format", StreamFormat(), 0, NULL) && AdspRequest("stream run", StreamRun(), 0, NULL);
}

static bool SendBlock(ULONG Block)
{
    APR_MESSAGE Message = StreamWrite(mMemory.Address + Block * BLOCK_DISTANCE, mHandle, BLOCK_BYTES, Block);

    __dsb(_ARM64_BARRIER_SY);
    (void)InterlockedAnd(&mFree, ~(1L << Block));
    return AdspPost(ADSP_PLAY, &Message, Block);
}

// Fills and sends every free block.  Position moves on; Ended is set when there is nothing left to play.
static bool FillBlocks(STREAM_FILL *Fill, uint32_t *Position, ULONG *Next, bool *Ended)
{
    while (!*Ended && (mFree & (1L << *Next)) != 0) {
        uint32_t Frames = Fill((int16_t *)(mMemory.Buffer + *Next * BLOCK_DISTANCE), STREAM_BLOCK_FRAMES, *Position);

        if (Frames == 0) {
            *Ended = true;
        } else if (!SendBlock(*Next)) {
            return false;
        } else {
            *Position += Frames;
            *Next = (*Next + 1) % BLOCKS;
        }
    }
    return true;
}

static bool Play(STREAM_FILL *Fill, STREAM_CHECK *Check)
{
    ULONG64  Begin = NowMs();
    ULONG64  LastBack = Begin;
    ULONG64  LastCheck = Begin;
    ULONG    Next = 0;
    ULONG    Gaps = 0;
    uint32_t Position = 0;
    bool     Ended = false;
    bool     Ok = FillBlocks(Fill, &Position, &Next, &Ended);

    while (Ok && !(Ended && mFree == ALL_BLOCKS)) {
        LONG Before = mFree;

        Ok = AdspPoll() && mFailed == 0;
        if (mFree != Before) {
            LastBack = NowMs();
        }
        if (mFree == ALL_BLOCKS && !Ended) {
            Gaps++;                             // the last block may also end here, so one is normal
        }
        Ok = Ok && FillBlocks(Fill, &Position, &Next, &Ended);
        if (NowMs() - LastBack > STALL_MS) {
            LogF("stream: STALLED, free blocks 0x%lx", mFree);
            Ok = false;
        }
        if (Ok && NowMs() - LastCheck > CHECK_MS) {
            LastCheck = NowMs();
            Ok = Check();
        }
        SleepMs(POLL_MS);
    }
    LogF("result: stream %s, %u frames in %llu ms, %lu gaps, %ld failed blocks", Ok ? "PLAYED" : "stopped early",
         Position, NowMs() - Begin, Gaps, mFailed);
    SoundMemoryLogFaults();
    return Ok;
}

bool StreamPlay(STREAM_FILL *Fill, STREAM_CHECK *Check)
{
    bool Ok;

    (void)ExSetTimerResolution(TIMER_100NS, TRUE);
    Ok = Play(Fill, Check);
    (void)ExSetTimerResolution(0, FALSE);
    return Ok;
}

void StreamStop(void)
{
    if (mStreamOpen) {
        (void)AdspRequest("stream close", StreamClose(), 0, NULL);
    }
    if (mDeviceOpen) {
        (void)AdspRequest("stream device close", StreamCloseDevice(mDevice), 0, NULL);
    }
    if (mMapped) {
        (void)AdspRequest("stream memory release", StreamUnmap(mHandle), 0, NULL);
    }
    mStreamOpen = false;
    mDeviceOpen = false;
    mMapped = false;
    AdspListen(ADSP_PLAY, NULL);
    SoundMemoryBlock(&mMemory);
}

void StreamFree(void)
{
    SoundMemoryFree(&mMemory);
}
