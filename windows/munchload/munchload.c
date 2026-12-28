/*
 * munchload - loads the Wi-Fi chip's firmware from inside Windows without the Qualcomm driver, on Xiaomi munch.
 *
 * A diagnosis aid for docs/pcie-wifi-experiment.md, not part of a normal installation.  It is started by hand while
 * the Wi-Fi device is disabled, runs once, writes C:\munch-load\munch-load.log and does nothing more until it is
 * stopped.  Unlike munchpeek it controls the chip.
 */
#include <ntifs.h>                                // ntddk.h plus ZwFlushBuffersFile
#include <ntstrsafe.h>
#include "loadcore.h"
#include "../../Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe/MunchPowerDump.h"

#define POOL_TAG        'daoL'
#define LOG_CAPACITY    (256 * 1024)
#define LINE_CAPACITY   256
#define HIGHEST_ADDRESS 0xFFFFFFFFULL             // the port passes on 32-bit addresses in every working test
#define TICK_100NS      10000                     // 1 ms
#define PCIE0_RESET     0x6B000                   // the only clock controller registers this driver may write
#define PCIE0_PHY_RESET 0x6C01C
#define SMMU_BANKS      0x80000                   // in the SMMU only the fault status of a context bank may be written
#define SMMU_PAGE_MASK  0xFFF
#define SMMU_CB_FSR     0x58
#define STALL_STEP_US   25                        // the documented limit for one call is 50

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD LoadUnload;
KSTART_ROUTINE LoadThread;

typedef struct {
    ULONG64 Address;
    ULONG   Size;
    ULONG   Protection;
} WINDOW;

static const WINDOW mWindows[RegionCount] = {
    { 0x00100000, 0x91000, PAGE_READWRITE | PAGE_NOCACHE },     // RegionGcc
    { 0x60000000, 0x2000, PAGE_READWRITE | PAGE_NOCACHE },     // RegionRootPort, and the iATU behind it
    { 0x60100000, 0x1000, PAGE_READWRITE | PAGE_NOCACHE },     // RegionChip
    { 0x15000000, 0x100000, PAGE_READWRITE | PAGE_NOCACHE },    // RegionSmmu
    { 0x0F900000, 0x80000, PAGE_READWRITE | PAGE_NOCACHE },     // RegionPins
    { 0x18220000, 0x3000, PAGE_READWRITE | PAGE_NOCACHE },     // RegionRsc
    { 0x0C440000, 0x2000, PAGE_READONLY | PAGE_NOCACHE },      // RegionArbiter
    { 0x0E600000, 0x10000, PAGE_READWRITE | PAGE_NOCACHE },    // RegionObserver
    { 0x01C00000, 0x7000, PAGE_READWRITE | PAGE_NOCACHE },     // RegionParf, and the PHY behind it
    { 0, 0x100000, PAGE_READWRITE | PAGE_NOCACHE },            // RegionBar: address from LoadMapBar
};

static PUCHAR   mMapped[RegionCount];
static PULONG   mFile;                            // start of the firmware file as installed
static volatile ULONG *mBuffers[BufferCount];     // what the chip reads
static PCHAR    mLog;
static ULONG    mLogLength;
static ULONG    mLogWritten;
static HANDLE   mLogFile;
static PETHREAD mThread;

static BOOLEAN ValidOffset(LOAD_REGION Region, U32 Offset)
{
    if ((Offset & 3) == 0 && mMapped[Region] != NULL && Offset <= mWindows[Region].Size - 4) {
        return TRUE;
    }
    LoadLog("bad offset %x in region %d\n", Offset, (int)Region);
    return FALSE;
}

U32 LoadRead(LOAD_REGION Region, U32 Offset)
{
    return ValidOffset(Region, Offset) ? READ_REGISTER_ULONG((PULONG)(mMapped[Region] + Offset)) : 0xFFFFFFFF;
}

void LoadWrite(LOAD_REGION Region, U32 Offset, U32 Value)
{
    if (Region == RegionGcc && Offset != PCIE0_RESET && Offset != PCIE0_PHY_RESET) {
        return;
    }
    if (Region == RegionSmmu && (Offset < SMMU_BANKS || (Offset & SMMU_PAGE_MASK) != SMMU_CB_FSR)) {
        return;
    }
    if (ValidOffset(Region, Offset) && (mWindows[Region].Protection & PAGE_READWRITE) != 0) {
        WRITE_REGISTER_ULONG((PULONG)(mMapped[Region] + Offset), Value);
    }
}

// MunchPowerDump.c and MunchChipCycle.c work with physical addresses.
static LOAD_REGION FindRegion(unsigned int Address)
{
    ULONG I;

    for (I = 0; I < RegionBar; I++) {
        if (Address >= mWindows[I].Address && Address - mWindows[I].Address < mWindows[I].Size) {
            break;
        }
    }
    return (LOAD_REGION)I;                        // RegionBar if there is none
}

unsigned int PowerRead(unsigned int Address)
{
    LOAD_REGION Region = FindRegion(Address);

    if (Region == RegionBar) {
        LoadLog("no region for %08x\n", Address);
        return 0xFFFFFFFF;
    }
    return LoadRead(Region, Address - (U32)mWindows[Region].Address);
}

void PowerWrite(unsigned int Address, unsigned int Value)
{
    LOAD_REGION Region = FindRegion(Address);

    if (Region == RegionRsc || Region == RegionObserver || Region == RegionPins || Region == RegionParf ||
        Region == RegionRootPort || Region == RegionGcc) {
        LoadWrite(Region, Address - (U32)mWindows[Region].Address, Value);
    }
}

void PowerDelayUs(unsigned int Us)
{
    if (Us >= 1000) {
        LoadSleepMs(Us / 1000);
    } else {
        KeStallExecutionProcessor(Us);
    }
}

void PowerLog(const char *Name, unsigned int Number, const unsigned int *Values, unsigned int Count)
{
    unsigned int I;

    LoadLog("power %s %x:", Name, Number);
    for (I = 0; I < Count; I++) {
        LoadLog(" %02x", Values[I]);
    }
    LoadLog("\n");
}

static BOOLEAN MapRegion(LOAD_REGION Region, ULONG64 Address)
{
    PHYSICAL_ADDRESS Physical;

    Physical.QuadPart = (LONGLONG)Address;
    mMapped[Region] = MmMapIoSpaceEx(Physical, mWindows[Region].Size, mWindows[Region].Protection);
    return mMapped[Region] != NULL;
}

int LoadMapBar(U32 Address)
{
    return MapRegion(RegionBar, Address);
}

// Word by word: uncached memory does not allow the unaligned accesses of RtlCopyMemory.
U64 LoadFillBuffer(LOAD_BUFFER Buffer)
{
    ULONG I;

    for (I = 0; I < LOAD_BUFFER_SIZE / 4; I++) {
        mBuffers[Buffer][I] = mFile[I];
    }
    KeMemoryBarrier();
    return (U64)MmGetPhysicalAddress((PVOID)mBuffers[Buffer]).QuadPart;
}

U32 LoadCheckBuffer(LOAD_BUFFER Buffer)
{
    ULONG I;
    U32   Different = 0;

    for (I = 0; I < LOAD_BUFFER_SIZE / 4; I++) {
        Different += (mBuffers[Buffer][I] != mFile[I]);
    }
    return Different;
}

U64 LoadNowUs(void)
{
    LARGE_INTEGER Frequency;
    LARGE_INTEGER Counter = KeQueryPerformanceCounter(&Frequency);

    return (U64)(Counter.QuadPart / Frequency.QuadPart) * 1000000 +
           (U64)(Counter.QuadPart % Frequency.QuadPart) * 1000000 / Frequency.QuadPart;
}

void LoadSleepMs(U32 Ms)
{
    LARGE_INTEGER Delay;

    Delay.QuadPart = -(LONGLONG)Ms * TICK_100NS;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

void LoadStallUs(U32 Us)
{
    U32 Done;

    for (Done = 0; Done < Us; Done += STALL_STEP_US) {
        KeStallExecutionProcessor(STALL_STEP_US);
    }
}

void LoadLog(const char *Format, ...)
{
    char    Line[LINE_CAPACITY];
    size_t  Length;
    va_list Args;

    va_start(Args, Format);
    (void)RtlStringCbVPrintfA(Line, sizeof(Line), Format, Args);   // a cut line is fine
    va_end(Args);
    if (!NT_SUCCESS(RtlStringCbLengthA(Line, sizeof(Line), &Length)) || mLogLength + Length > LOG_CAPACITY) {
        return;
    }
    RtlCopyMemory(mLog + mLogLength, Line, Length);
    mLogLength += (ULONG)Length;
}

void LoadFlush(void)
{
    IO_STATUS_BLOCK Io;

    if (mLogFile == NULL || mLogWritten == mLogLength) {
        return;
    }
    if (NT_SUCCESS(ZwWriteFile(mLogFile, NULL, NULL, NULL, &Io, mLog + mLogWritten, mLogLength - mLogWritten, NULL, NULL))) {
        mLogWritten = mLogLength;
        ZwFlushBuffersFile(mLogFile, &Io);
    }
}

static NTSTATUS OpenFile(PCWSTR Path, ACCESS_MASK Access, ULONG Disposition, ULONG Options, PHANDLE Handle)
{
    UNICODE_STRING    Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK   Io;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return ZwCreateFile(Handle, Access | SYNCHRONIZE, &Attributes, &Io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                        Disposition, Options | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
}

// The script creates this file if the firmware's own test of the switching has worked in this boot.
int LoadCycleAllowed(void)
{
    HANDLE Handle;

    if (!NT_SUCCESS(OpenFile(L"\\??\\C:\\munch-load\\cycle.ok", GENERIC_READ, FILE_OPEN, 0, &Handle))) {
        return 0;
    }
    ZwClose(Handle);
    return 1;
}

static NTSTATUS ReadFirmwareFile(void)
{
    HANDLE          Handle;
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER   Offset;
    NTSTATUS        Status;

    mFile = ExAllocatePool2(POOL_FLAG_NON_PAGED, LOAD_BUFFER_SIZE, POOL_TAG);
    if (mFile == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Status = OpenFile(L"\\SystemRoot\\System32\\drivers\\wlanfw20.mbn", GENERIC_READ, FILE_OPEN, 0, &Handle);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    Offset.QuadPart = 0;
    Status = ZwReadFile(Handle, NULL, NULL, NULL, &Io, mFile, LOAD_BUFFER_SIZE, &Offset, NULL);
    if (NT_SUCCESS(Status) && Io.Information != LOAD_BUFFER_SIZE) {
        Status = STATUS_END_OF_FILE;
    }
    ZwClose(Handle);
    return Status;
}

static NTSTATUS AllocateBuffers(void)
{
    static const ULONG Protections[BufferCount] = { PAGE_READWRITE | PAGE_NOCACHE, PAGE_READWRITE };
    PHYSICAL_ADDRESS   Zero;
    PHYSICAL_ADDRESS   Highest;
    ULONG              I;

    Zero.QuadPart = 0;
    Highest.QuadPart = HIGHEST_ADDRESS;
    for (I = 0; I < BufferCount; I++) {
        mBuffers[I] = MmAllocateContiguousNodeMemory(LOAD_BUFFER_SIZE, Zero, Highest, Zero, Protections[I],
                                                     MM_ANY_NODE_OK);
        if (mBuffers[I] == NULL) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    return STATUS_SUCCESS;
}

static void FreeBuffers(void)
{
    ULONG I;

    for (I = 0; I < BufferCount; I++) {
        if (mBuffers[I] != NULL) {
            MmFreeContiguousMemory((PVOID)mBuffers[I]);
            mBuffers[I] = NULL;
        }
    }
}

static void Cleanup(void)
{
    ULONG I;

    FreeBuffers();
    for (I = 0; I < RegionCount; I++) {
        if (mMapped[I] != NULL) {
            MmUnmapIoSpace(mMapped[I], mWindows[I].Size);
            mMapped[I] = NULL;
        }
    }
    if (mLogFile != NULL) {
        ZwClose(mLogFile);
        mLogFile = NULL;
    }
    if (mFile != NULL) {
        ExFreePoolWithTag(mFile, POOL_TAG);
        mFile = NULL;
    }
    if (mLog != NULL) {
        ExFreePoolWithTag(mLog, POOL_TAG);
        mLog = NULL;
    }
}

_Use_decl_annotations_
VOID LoadThread(PVOID Context)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);
    ExSetTimerResolution(TICK_100NS, TRUE);
    Status = ReadFirmwareFile();
    if (NT_SUCCESS(Status)) {
        Status = AllocateBuffers();
    }
    LoadLog("prepared: %08x\n", (U32)Status);
    LoadFlush();
    if (NT_SUCCESS(Status) && !LoadRun()) {
        // The chip may still write to them: losing 1 MB until the next restart is better than corrupted memory.
        RtlZeroMemory((PVOID)mBuffers, sizeof(mBuffers));
    }
    LoadFlush();
    ExSetTimerResolution(0, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

_Use_decl_annotations_
VOID LoadUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    KeWaitForSingleObject(mThread, Executive, KernelMode, FALSE, NULL);   // the test always ends by itself
    ObDereferenceObject(mThread);
    Cleanup();
}

static NTSTATUS Prepare(void)
{
    ULONG I;

    mLog = ExAllocatePool2(POOL_FLAG_NON_PAGED, LOG_CAPACITY, POOL_TAG);
    if (mLog == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    for (I = 0; I < RegionCount; I++) {
        if (I != RegionBar && !MapRegion((LOAD_REGION)I, mWindows[I].Address)) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    // The script creates the folder.  Without a log there is no point in running.
    return OpenFile(L"\\??\\C:\\munch-load\\munch-load.log", FILE_GENERIC_WRITE, FILE_OVERWRITE_IF, FILE_WRITE_THROUGH,
                    &mLogFile);
}

static NTSTATUS StartThread(void)
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE            Handle;
    NTSTATUS          Status;

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, LoadThread, NULL);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    // A kernel handle that was just created: this cannot fail.
    (void)ObReferenceObjectByHandle(Handle, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&mThread, NULL);
    ZwClose(Handle);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RegistryPath);
    Status = Prepare();
    if (NT_SUCCESS(Status)) {
        Status = StartThread();
    }
    if (!NT_SUCCESS(Status)) {
        Cleanup();
        return Status;
    }
    DriverObject->DriverUnload = LoadUnload;
    return STATUS_SUCCESS;
}
