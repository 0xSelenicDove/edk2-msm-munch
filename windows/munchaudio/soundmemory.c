/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* soundmemory - see soundmemory.h */
#include "soundmemory.h"
#include "smmucore.h"
#include "../munchuart/filelog.h"

#define SMMU_BASE           0x15000000ULL
#define ADSP_STREAM_ID      0x1801U             // the audio processor's accesses to sound buffers
#define ADSP_STREAM_BITS    (1ULL << 32)        // selects that stream in the addresses we hand over
#define HIGHEST_ADDRESS     0xFFFFFFFFLL        // the audio processor passes on 32 address bits

static EX_PUSH_LOCK    mLock;
static ULONG           mUsers;
static volatile UCHAR *mSmmu;
static SMMU_PASS       mPass;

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

bool SoundMemoryAllocate(SOUND_MEMORY *Memory, ULONG Size)
{
    PHYSICAL_ADDRESS Low = { 0 };
    PHYSICAL_ADDRESS High;
    PHYSICAL_ADDRESS Boundary = { 0 };

    if (Memory->Buffer != NULL) {
        return true;
    }
    High.QuadPart = HIGHEST_ADDRESS;
    Memory->Buffer = MmAllocateContiguousMemorySpecifyCache(Size, Low, High, Boundary, MmWriteCombined);
    if (Memory->Buffer == NULL) {
        LogF("sound memory: no memory");
        return false;
    }
    Memory->Size = Size;
    Memory->Address = (ULONG64)MmGetPhysicalAddress(Memory->Buffer).QuadPart | ADSP_STREAM_BITS;
    return true;
}

void SoundMemoryFree(SOUND_MEMORY *Memory)
{
    if (Memory->Buffer != NULL) {
        MmFreeContiguousMemorySpecifyCache(Memory->Buffer, Memory->Size, MmWriteCombined);
        Memory->Buffer = NULL;
    }
}

// The caller holds the lock.
static void CloseGate(void)
{
    SmmuRestore(&mSmmuIo, &mPass);
    RtlZeroMemory(&mPass, sizeof(mPass));
    Unmap(mSmmu, SMMU_REGISTERS);
    mSmmu = NULL;
}

// The caller holds the lock.
static bool OpenGate(void)
{
    SMMU_PASS Pass;
    bool      Allowed;

    mSmmu = MapDevice(SMMU_BASE, SMMU_REGISTERS);
    if (mSmmu == NULL) {
        LogF("sound memory: cannot map the protection unit");
        return false;
    }
    Allowed = SmmuAllow(&mSmmuIo, ADSP_STREAM_ID, &Pass);
    mPass = Pass;
    LogF("result: memory access %s, entry %u was 0x%08x 0x%08x, %s, bank at 0x%x", Allowed ? "ALLOWED" : "not allowed",
         Pass.Entry, Pass.OldMatch, Pass.OldRoute, Pass.Changed ? "changed" : "not changed", Pass.BankOffset);
    if (!Allowed) {
        CloseGate();
    }
    return Allowed;
}

bool SoundMemoryAllow(SOUND_MEMORY *Memory)
{
    RtlZeroMemory(Memory->Buffer, Memory->Size);
    __dsb(_ARM64_BARRIER_SY);
    TakeLock(&mLock);
    Memory->Allowed = mUsers != 0 || OpenGate();
    mUsers += Memory->Allowed ? 1U : 0;
    GiveLock(&mLock);
    return Memory->Allowed;
}

void SoundMemoryBlock(SOUND_MEMORY *Memory)
{
    if (!Memory->Allowed) {
        return;
    }
    TakeLock(&mLock);
    Memory->Allowed = false;
    mUsers--;
    if (mUsers == 0) {
        CloseGate();
    }
    GiveLock(&mLock);
}

void SoundMemoryLogFaults(void)
{
    SMMU_FAULT Fault = SmmuFault(&mSmmuIo, &mPass);

    LogF("memory access: fault 0x%x at 0x%x%08x (0x%x), others 0x%x stream 0x%x", Fault.Status, Fault.AddressHigh,
         Fault.AddressLow, Fault.Syndrome, Fault.GlobalStatus, Fault.GlobalStream);
}
