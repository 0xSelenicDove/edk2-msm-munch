/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * adsp - see adsp.h
 *
 * Order of the steps: Linux qcom_q6v5_pas.c and lgs3137's elish-audio, which runs on the same chip.
 */
#include "adsp.h"
#include "firmwarecalls.h"
#include "glinkcore.h"
#include "mdtcore.h"
#include "smp2pcore.h"
#include "../munchuart/filelog.h"

#include <ntstrsafe.h>

// The firmware keeps this memory away from Windows ("PIL Reserved" in PlatformMemoryMapLib).
#define ADSP_MEMORY           0x8BB00000U
#define ADSP_MEMORY_SIZE      0x02500000U
#define SMEM_BASE             0x80900000ULL
#define SMEM_SIZE             0x00200000U
#define SMEM_LOCK_BASE        0x01F43000ULL     // TCSR mutex 3
#define SMEM_LOCK_SIZE        0x1000U
#define SMEM_LOCK_OWNER       1U                // the application processor
#define SMEM_LOCK_TIMEOUT_MS  1000U
#define IPCC_BASE             0x00408000ULL
#define IPCC_SIZE             0x1000U
#define IPCC_SEND             0x0CU
#define IPCC_ADSP             (3U << 16)
#define IPCC_SIGNAL_GLINK     0U
#define IPCC_SIGNAL_SMP2P     2U

#define GLINK_ITEM_DESCRIPTOR 478U
#define GLINK_ITEM_OUR_QUEUE  479U
#define GLINK_ITEM_THEIR_QUEUE 480U
#define GLINK_DESCRIPTOR_SIZE 32U
#define GLINK_QUEUE_SIZE      0x4000U
#define START_TIMEOUT_MS      5000U
#define STOP_TIMEOUT_MS       1000U
#define HIGHEST_ADDRESS       0xFFFFFFFFLL

#define APR_HEADER_WORDS      5U
#define APR_HEADER_SIZE       (4U * APR_HEADER_WORDS)
#define APR_COMMAND_FIELD     0x0250U           // sequenced command, 20-byte header
#define APR_DOMAIN_ADSP       4U
#define APR_DOMAIN_APPS       5U
#define APR_BASIC_ANSWER      0x000110E8U
#define APR_POSTED            0x80000000U      // token flag of commands whose answer goes to the listener
#define APR_STREAM_SHIFT      16U               // which stream, in the token of a posted command
#define ANSWER_TIMEOUT_MS     1000U
#define SERVICE_START_MS      3000U
#define SERVICE_CORE          3U
#define CORE_GET_STATE        0x0001290CU

static volatile UCHAR *mSmemBase;
static volatile UCHAR *mSmemLock;
static volatile UCHAR *mIpcc;
static SMEM            mSmem;
static SMP2P           mSmp2p;
static GLINK           mGlink;
static bool            mClaimed;                // the secure firmware has accepted the image header
static bool            mRunning;
static bool            mRailsOn;
static EX_PUSH_LOCK    mLock;                   // for the connection and everything below
static ULONG           mToken;
static APR_REPLY      *mReply;
static ADSP_LISTENER  *mListeners[ADSP_STREAMS];
static bool            mAnswered;

static void Ring(ULONG Signal)
{
    __dsb(_ARM64_BARRIER_SY);
    RegWrite(mIpcc, IPCC_SEND, IPCC_ADSP | Signal);
}

static void GlinkKick(void *Context)
{
    UNREFERENCED_PARAMETER(Context);
    Ring(IPCC_SIGNAL_GLINK);
}

static void CopyReply(APR_REPLY *Reply, ULONG Opcode, const uint8_t *Payload, ULONG Length)
{
    Reply->Opcode = Opcode;
    Reply->Length = min(Length, (ULONG)sizeof(Reply->Words));
    RtlZeroMemory(Reply->Words, sizeof(Reply->Words));
    RtlCopyMemory(Reply->Words, Payload, Reply->Length);
}

static void GlinkPacket(void *Context, const uint8_t *Data, uint32_t Length)
{
    static APR_REPLY Posted;
    ULONG            Header[APR_HEADER_WORDS];
    ULONG            HeaderSize;
    ULONG            Stream;

    UNREFERENCED_PARAMETER(Context);
    if (Length < APR_HEADER_SIZE) {
        return;
    }
    RtlCopyMemory(Header, Data, sizeof(Header));
    HeaderSize = ((Header[0] >> 4) & 0xF) * 4;
    if (HeaderSize < APR_HEADER_SIZE || HeaderSize > Length) {
        return;
    }
    Stream = (Header[3] & ~APR_POSTED) >> APR_STREAM_SHIFT;
    if ((Header[3] & APR_POSTED) != 0 && Stream < ADSP_STREAMS && mListeners[Stream] != NULL) {
        CopyReply(&Posted, Header[4], Data + HeaderSize, Length - HeaderSize);
        mListeners[Stream](Header[3] & 0xFFFFU, &Posted);
    } else if (mReply != NULL && Header[3] == mToken) {
        CopyReply(mReply, Header[4], Data + HeaderSize, Length - HeaderSize);
        mAnswered = true;
    } else {
        LogF("ADSP: packet 0x%08x that nobody asked for", Header[4]);
    }
}

static bool MapAll(void)
{
    mSmemBase = MapDevice(SMEM_BASE, SMEM_SIZE);
    mSmemLock = MapDevice(SMEM_LOCK_BASE, SMEM_LOCK_SIZE);
    mIpcc = MapDevice(IPCC_BASE, IPCC_SIZE);
    mSmem.Base = mSmemBase;
    mSmem.Size = SMEM_SIZE;
    return mSmemBase != NULL && mSmemLock != NULL && mIpcc != NULL && PowerOpen();
}

static bool LockSmem(void)
{
    ULONG64 End = NowMs() + SMEM_LOCK_TIMEOUT_MS;

    for (;;) {
        RegWrite(mSmemLock, 0, SMEM_LOCK_OWNER);
        if (RegRead(mSmemLock, 0) == SMEM_LOCK_OWNER) {
            return true;
        }
        if (NowMs() > End) {
            LogF("shared memory: locked by processor %lu", RegRead(mSmemLock, 0));
            return false;
        }
        SleepMs(1);
    }
}

static bool PrepareSharedMemory(void)
{
    SMEM_ITEM Descriptor = { 0, 0 };
    SMEM_ITEM Queue = { 0, 0 };
    bool      Ok;
    ULONG     I;

    if (!LockSmem()) {
        return false;
    }
    Ok = Smp2pStart(&mSmp2p, &mSmem);
    if (Ok) {
        Descriptor = SmemCreate(&mSmem, SMEM_HOST_APPS, SMEM_HOST_ADSP, GLINK_ITEM_DESCRIPTOR, GLINK_DESCRIPTOR_SIZE);
        Queue = SmemCreate(&mSmem, SMEM_HOST_APPS, SMEM_HOST_ADSP, GLINK_ITEM_OUR_QUEUE, GLINK_QUEUE_SIZE);
    }
    __dsb(_ARM64_BARRIER_SY);
    RegWrite(mSmemLock, 0, 0);
    Ok = Ok && Descriptor.Size == GLINK_DESCRIPTOR_SIZE && Queue.Offset != 0;
    for (I = 0; Ok && I < GLINK_DESCRIPTOR_SIZE; I += 4) {
        SmemWrite32(&mSmem, Descriptor.Offset + I, 0);
    }
    LogF("shared memory: %s", Ok ? "ready" : "FAILED");
    return Ok;
}

static bool CopySegment(PCWSTR Folder, volatile UCHAR *Memory, const MDT_SEGMENT *Segment)
{
    CHAR     Name[16];
    PUCHAR   Data = NULL;
    ULONG    Length = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Segment->FileSize != 0) {
        (void)RtlStringCbPrintfA(Name, sizeof(Name), "adsp.b%02u", Segment->FileIndex);
        Status = ReadWholeFile(Folder, Name, &Data, &Length);
        if (!NT_SUCCESS(Status) || Length != Segment->FileSize) {
            LogF("image: %s: status 0x%08x, %lu bytes instead of %u", Name, Status, Length, Segment->FileSize);
            if (Data != NULL) {
                ExFreePoolWithTag(Data, MUNCH_AUDIO_TAG);
            }
            return false;
        }
        RtlCopyMemory((PVOID)(Memory + Segment->Offset), Data, Length);
        ExFreePoolWithTag(Data, MUNCH_AUDIO_TAG);
    }
    RtlZeroMemory((PVOID)(Memory + Segment->Offset + Segment->FileSize), Segment->MemorySize - Segment->FileSize);
    return true;
}

static bool CopyImage(PCWSTR Folder, const MDT_IMAGE *Image)
{
    volatile UCHAR *Memory = MapReservedRam(ADSP_MEMORY, Image->ImageSize);
    bool            Ok = Memory != NULL;
    ULONG           I;

    for (I = 0; Ok && I < Image->Count; I++) {
        Ok = CopySegment(Folder, Memory, &Image->Segments[I]);
    }
    __dsb(_ARM64_BARRIER_SY);
    Unmap(Memory, Image->ImageSize);
    LogF("image: %s", Ok ? "copied" : "NOT COPIED");
    return Ok;
}

static bool WaitForReady(void)
{
    ULONG64 Begin = NowMs();
    ULONG   Last = 0;

    while (NowMs() - Begin < START_TIMEOUT_MS) {
        ULONG State;

        if (Smp2pPoll(&mSmp2p)) {
            Ring(IPCC_SIGNAL_SMP2P);
        }
        State = Smp2pState(&mSmp2p);
        if (State != Last) {
            LogF("ADSP: state 0x%x after %llu ms", State, NowMs() - Begin);
            Last = State;
        }
        if ((State & ADSP_CRASHED) != 0) {
            return false;
        }
        if (Smp2pIsUp(State)) {
            mRailsOn = !PowerVoteRails(false);
            return true;
        }
        SleepMs(1);
    }
    LogF("ADSP: NOT READY, state 0x%x", Last);
    return false;
}

// Metadata: the image header in memory that the secure firmware can read.  It has to stay until the start is over.
static bool StartImage(PCWSTR Folder, const MDT_IMAGE *Image, ULONG64 MetadataAddress)
{
    if (!PasInitImage(MetadataAddress)) {
        return false;
    }
    mClaimed = true;
    if (!PasSetupMemory(ADSP_MEMORY, Image->ImageSize) || !CopyImage(Folder, Image) || !PrepareSharedMemory()) {
        return false;
    }
    mRailsOn = PowerVoteRails(true);
    if (!mRailsOn || !PowerTellAop(true)) {
        return false;
    }
    mRunning = PasStart();
    return mRunning && WaitForReady();
}

static bool LoadAndStart(PCWSTR Folder)
{
    static MDT_IMAGE Image;
    PHYSICAL_ADDRESS Low = { 0 };
    PHYSICAL_ADDRESS High;
    PHYSICAL_ADDRESS Boundary = { 0 };
    PUCHAR           File = NULL;
    PVOID            Metadata;
    ULONG            Length = 0;
    NTSTATUS         Status = ReadWholeFile(Folder, "adsp.mdt", &File, &Length);
    bool             Ok;

    if (!NT_SUCCESS(Status)) {
        LogF("image: cannot read adsp.mdt, status 0x%08x", Status);
        return false;
    }
    if (!MdtParse(File, Length, ADSP_MEMORY, ADSP_MEMORY_SIZE, &Image)) {
        LogF("image: adsp.mdt is not usable");
        ExFreePoolWithTag(File, MUNCH_AUDIO_TAG);
        return false;
    }
    LogF("image: %u segments, 0x%x bytes", Image.Count, Image.ImageSize);
    High.QuadPart = HIGHEST_ADDRESS;
    Metadata = MmAllocateContiguousMemorySpecifyCache(ROUND_TO_PAGES(Length), Low, High, Boundary, MmWriteCombined);
    if (Metadata == NULL) {
        ExFreePoolWithTag(File, MUNCH_AUDIO_TAG);
        return false;
    }
    RtlZeroMemory(Metadata, ROUND_TO_PAGES(Length));
    RtlCopyMemory(Metadata, File, Length);
    ExFreePoolWithTag(File, MUNCH_AUDIO_TAG);
    __dsb(_ARM64_BARRIER_SY);
    Ok = StartImage(Folder, &Image, (ULONG64)MmGetPhysicalAddress(Metadata).QuadPart);
    MmFreeContiguousMemorySpecifyCache(Metadata, ROUND_TO_PAGES(Length), MmWriteCombined);
    return Ok;
}

static bool OpenChannel(void)
{
    static const GLINK_OPS Ops = { NULL, GlinkKick, GlinkPacket };
    ULONG64                End = NowMs() + START_TIMEOUT_MS;
    SMEM_ITEM              Descriptor = SmemFind(&mSmem, SMEM_HOST_APPS, SMEM_HOST_ADSP, GLINK_ITEM_DESCRIPTOR);
    SMEM_ITEM              Ours = SmemFind(&mSmem, SMEM_HOST_APPS, SMEM_HOST_ADSP, GLINK_ITEM_OUR_QUEUE);
    SMEM_ITEM              Theirs = { 0, 0 };

    while (Theirs.Offset == 0 && NowMs() < End) {
        Theirs = SmemFind(&mSmem, SMEM_HOST_APPS, SMEM_HOST_ADSP, GLINK_ITEM_THEIR_QUEUE);
        SleepMs(1);
    }
    if (!GlinkStart(&mGlink, &mSmem, &Ops, Descriptor, Ours, Theirs, "apr_audio_svc")) {
        LogF("G-Link: cannot start, queues at 0x%x 0x%x 0x%x", Descriptor.Offset, Ours.Offset, Theirs.Offset);
        return false;
    }
    while (!mGlink.Open && !mGlink.Broken && NowMs() < End) {
        GlinkPoll(&mGlink);
        SleepMs(1);
    }
    LogF("G-Link: audio channel %s, broken %u, peer channel %u", mGlink.Open ? "OPEN" : "NOT OPEN", mGlink.Broken,
         mGlink.PeerId);
    return mGlink.Open;
}

bool AdspStart(PCWSTR Folder)
{
    if (!MapAll()) {
        LogF("cannot map the hardware");
        return false;
    }
    mSmp2p.Smem = mSmem;
    if ((Smp2pState(&mSmp2p) & (ADSP_READY | ADSP_HANDOVER)) != 0) {
        LogF("ADSP: already started since the phone was switched on; restart the phone first");
        return false;
    }
    PasLogSupport();
    return LoadAndStart(Folder) && OpenChannel();
}

void AdspStop(void)
{
    if (mRunning) {
        ULONG64 End = NowMs() + STOP_TIMEOUT_MS;

        Smp2pRequestStop(&mSmp2p);
        Ring(IPCC_SIGNAL_SMP2P);
        while ((Smp2pState(&mSmp2p) & (ADSP_STOPPED | ADSP_CRASHED)) == 0 && NowMs() < End) {
            SleepMs(1);
        }
        LogF("ADSP: state 0x%x before the shutdown", Smp2pState(&mSmp2p));
    }
    if (mClaimed) {
        if (PasShutdown()) {
            Smp2pForget(&mSmp2p);
        }
        (void)PowerTellAop(false);
    }
    if (mRailsOn) {
        (void)PowerVoteRails(false);
    }
    mClaimed = false;
    mRunning = false;
    mRailsOn = false;
    PowerClose();
    Unmap(mSmemBase, SMEM_SIZE);
    Unmap(mSmemLock, SMEM_LOCK_SIZE);
    Unmap(mIpcc, IPCC_SIZE);
    mSmemBase = NULL;
    mSmemLock = NULL;
    mIpcc = NULL;
}

static bool Send(const APR_MESSAGE *Message, ULONG Token, ULONG64 End)
{
    ULONG        Packet[APR_HEADER_WORDS + APR_MESSAGE_WORDS] = { 0 };
    GLINK_RESULT Sent;

    if (Message->Length > sizeof(Message->Words)) {
        return false;
    }
    Packet[0] = APR_COMMAND_FIELD | ((APR_HEADER_SIZE + Message->Length) << 16);
    Packet[1] = Message->Service | (APR_DOMAIN_APPS << 8) | (Message->Port << 16);
    Packet[2] = Message->Service | (APR_DOMAIN_ADSP << 8) | (Message->Port << 16);
    Packet[3] = Token;
    Packet[4] = Message->Opcode;
    RtlCopyMemory(&Packet[APR_HEADER_WORDS], Message->Words, Message->Length);
    do {
        GlinkPoll(&mGlink);
        Sent = GlinkSend(&mGlink, Packet, APR_HEADER_SIZE + Message->Length);
        if (Sent == GLINK_WAIT) {
            SleepMs(1);
        }
    } while (Sent == GLINK_WAIT && NowMs() < End);
    return Sent == GLINK_SENT;
}

bool AdspCommand(const APR_MESSAGE *Message, ULONG TimeoutMs, APR_REPLY *Reply)
{
    ULONG64 End;
    bool    Sent;
    bool    Answered;

    TakeLock(&mLock);
    End = NowMs() + TimeoutMs;
    mToken = (mToken + 1) & ~APR_POSTED;
    mReply = Reply;
    mAnswered = false;
    Sent = Send(Message, mToken, End);
    while (Sent && !mAnswered && !mGlink.Broken && NowMs() < End) {
        GlinkPoll(&mGlink);
        SleepMs(1);
    }
    mReply = NULL;
    Answered = mAnswered;
    GiveLock(&mLock);
    if (!Answered) {
        LogF("ADSP: no answer to 0x%08x (sent %u, broken %u)", Message->Opcode, Sent, mGlink.Broken);
    }
    return Answered;
}

bool AdspRequest(PCSTR Name, APR_MESSAGE Message, ULONG Wanted, APR_REPLY *Reply)
{
    APR_REPLY  Unused;
    APR_REPLY *Answer = Reply != NULL ? Reply : &Unused;
    bool       Ok;

    RtlZeroMemory(Answer, sizeof(*Answer));
    Ok = AdspCommand(&Message, ANSWER_TIMEOUT_MS, Answer);
    if (Wanted != 0) {
        Ok = Ok && Answer->Opcode == Wanted && Answer->Length >= 4;
    } else {
        Ok = Ok && Answer->Opcode == APR_BASIC_ANSWER && Answer->Length >= 8 && Answer->Words[0] == Message.Opcode &&
             Answer->Words[1] == 0;
    }
    LogF("%s: %s (answer 0x%08x, 0x%x, 0x%x)", Name, Ok ? "ok" : "REFUSED", Answer->Opcode, Answer->Words[0],
         Answer->Words[1]);
    return Ok;
}

void AdspListen(ADSP_STREAM Stream, ADSP_LISTENER *Listener)
{
    TakeLock(&mLock);
    mListeners[Stream] = Listener;
    GiveLock(&mLock);
}

bool AdspPost(ADSP_STREAM Stream, const APR_MESSAGE *Message, ULONG Number)
{
    bool Sent;

    TakeLock(&mLock);
    Sent = Send(Message, APR_POSTED | ((ULONG)Stream << APR_STREAM_SHIFT) | Number, NowMs() + ANSWER_TIMEOUT_MS);
    GiveLock(&mLock);
    return Sent;
}

bool AdspPoll(void)
{
    bool Ok;

    TakeLock(&mLock);
    GlinkPoll(&mGlink);
    Ok = !mGlink.Broken;
    GiveLock(&mLock);
    return Ok;
}

bool AdspWaitForServices(void)
{
    static APR_REPLY Reply;
    APR_MESSAGE      Message = { SERVICE_CORE, 0, CORE_GET_STATE, 0, { 0 } };
    ULONG64          End = NowMs() + SERVICE_START_MS;

    do {
        if (AdspCommand(&Message, ANSWER_TIMEOUT_MS, &Reply) && Reply.Opcode == CORE_GET_STATE + 1 &&
            Reply.Length >= 4 && Reply.Words[0] != 0) {
            return true;
        }
        SleepMs(20);
    } while (NowMs() < End);
    LogF("ADSP: the services did not start");
    return false;
}
