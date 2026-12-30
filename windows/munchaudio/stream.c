/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * stream - see stream.h
 *
 * Order of the steps: Linux q6asm-dai.c and lgs3137's elish-audio, which runs on the same chip.
 */
#include "stream.h"
#include "adsp.h"
#include "smmucore.h"
#include "streamcore.h"
#include "../munchuart/filelog.h"

#define SMMU_BASE           0x15000000ULL
#define ADSP_STREAM_ID      0x1801U             // the audio processor's accesses to sound buffers
#define ADSP_STREAM_BITS    (1ULL << 32)        // selects that stream in the addresses we hand over
#define HIGHEST_ADDRESS     0xFFFFFFFFLL        // the audio processor passes on 32 address bits
#define BLOCKS              STREAM_BLOCKS
#define BLOCK_BYTES         (STREAM_BLOCK_FRAMES * 4U)
#define BLOCK_DISTANCE      PAGE_SIZE           // the audio processor wants aligned blocks
#define BUFFER_SIZE         (BLOCKS * BLOCK_DISTANCE)
#define ALL_BLOCKS          ((1U << BLOCKS) - 1U)
#define STALL_MS            500U
#define CHECK_MS            250U
#define POLL_MS             2U
#define TIMER_100NS         10000U              // 1 ms; the usual 15.6 ms would eat most of the reserve

static volatile UCHAR *mSmmu;
static SMMU_PASS       mPass;
static PUCHAR          mBuffer;
static ULONG64         mBufferAddress;          // as the audio processor sees it
static ULONG           mHandle;
static ULONG           mDevice;
static bool            mMapped;
static bool            mDeviceOpen;
static bool            mStreamOpen;
static ULONG           mFree;                   // blocks that are ours, one bit each
static ULONG           mFailed;

static uint32_t SmmuRead(void *Context, uint32_t Offset)
{
    UNREFERENCED_PARAMETER(Context);
    return RegRead(mSmmu, Offset);
}

static void SmmuWrite(void *Context, uint32_t Offset, uint32_t Value)
{
    UNREFERENCED_PARAMETER(Context);
    RegWrite(mSmmu, Offset, Value);
    __dsb(_ARM64_BARRIER_SY);
}

static const SMMU_IO mSmmuIo = { NULL, SmmuRead, SmmuWrite };

static void BlockDone(ULONG Number, const APR_REPLY *Reply)
{
    if (Number >= BLOCKS) {
        return;
    }
    mFree |= 1U << Number;
    if (Reply->Opcode == STREAM_WRITE_DONE && Reply->Words[3] == 0) {
        return;
    }
    if (mFailed == 0) {
        LogF("stream: block %lu FAILED (answer 0x%08x, 0x%x, 0x%x)", Number, Reply->Opcode, Reply->Words[1],
             Reply->Words[3]);
    }
    mFailed++;
}

static bool OpenMemory(void)
{
    PHYSICAL_ADDRESS Low = { 0 };
    PHYSICAL_ADDRESS High;
    PHYSICAL_ADDRESS Boundary = { 0 };

    if (mBuffer != NULL && mSmmu != NULL) {
        return true;
    }
    High.QuadPart = HIGHEST_ADDRESS;
    if (mBuffer == NULL) {
        mBuffer = MmAllocateContiguousMemorySpecifyCache(BUFFER_SIZE, Low, High, Boundary, MmWriteCombined);
    }
    if (mSmmu == NULL) {
        mSmmu = MapDevice(SMMU_BASE, SMMU_REGISTERS);
    }
    if (mBuffer == NULL || mSmmu == NULL) {
        LogF("stream: no memory");
        return false;
    }
    mBufferAddress = (ULONG64)MmGetPhysicalAddress(mBuffer).QuadPart | ADSP_STREAM_BITS;
    return true;
}

// Asked before every stream: the entry may be gone after the phone slept.
static bool AllowMemory(void)
{
    SMMU_PASS Pass;
    bool      Allowed = SmmuAllow(&mSmmuIo, ADSP_STREAM_ID, &Pass);

    if (Pass.Changed || !mPass.Changed) {
        mPass = Pass;                           // else: still our own entry, keep what it replaced
    }
    LogF("result: memory access %s, buffer 0x%llx, entry %u was 0x%08x 0x%08x, %s, bank at 0x%x",
         Allowed ? "ALLOWED" : "not allowed", mBufferAddress, Pass.Entry, Pass.OldMatch, Pass.OldRoute,
         Pass.Changed ? "changed" : "not changed", Pass.BankOffset);
    return Allowed;
}

bool StreamStart(void)
{
    static APR_REPLY Reply;

    mFailed = 0;
    mFree = ALL_BLOCKS;
    AdspListen(BlockDone);
    if (!OpenMemory() || !AllowMemory()) {
        return false;
    }
    RtlZeroMemory(mBuffer, BUFFER_SIZE);
    __dsb(_ARM64_BARRIER_SY);
    mMapped = AdspRequest("stream memory", StreamMap(mBufferAddress, BUFFER_SIZE), STREAM_MAPPED, &Reply);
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
    APR_MESSAGE Message = StreamWrite(mBufferAddress + Block * BLOCK_DISTANCE, mHandle, BLOCK_BYTES, Block);

    __dsb(_ARM64_BARRIER_SY);
    mFree &= ~(1U << Block);
    return AdspPost(&Message, Block);
}

// Fills and sends every free block.  Position moves on; Ended is set when there is nothing left to play.
static bool FillBlocks(STREAM_FILL *Fill, uint32_t *Position, ULONG *Next, bool *Ended)
{
    while (!*Ended && (mFree & (1U << *Next)) != 0) {
        uint32_t Frames = Fill((int16_t *)(mBuffer + *Next * BLOCK_DISTANCE), STREAM_BLOCK_FRAMES, *Position);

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

static void LogFaults(void)
{
    SMMU_FAULT Fault = SmmuFault(&mSmmuIo, &mPass);

    LogF("memory access: fault 0x%x at 0x%x%08x (0x%x), others 0x%x stream 0x%x", Fault.Status, Fault.AddressHigh,
         Fault.AddressLow, Fault.Syndrome, Fault.GlobalStatus, Fault.GlobalStream);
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
        ULONG Before = mFree;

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
    LogF("result: stream %s, %u frames in %llu ms, %lu gaps, %lu failed blocks", Ok ? "PLAYED" : "stopped early",
         Position, NowMs() - Begin, Gaps, mFailed);
    LogFaults();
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
    AdspListen(NULL);
}

void StreamFree(void)
{
    if (mSmmu != NULL) {
        SmmuRestore(&mSmmuIo, &mPass);
        RtlZeroMemory(&mPass, sizeof(mPass));
        Unmap(mSmmu, SMMU_REGISTERS);
        mSmmu = NULL;
    }
    if (mBuffer != NULL) {
        MmFreeContiguousMemorySpecifyCache(mBuffer, BUFFER_SIZE, MmWriteCombined);
        mBuffer = NULL;
    }
}
