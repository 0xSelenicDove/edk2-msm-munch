/*
 * munchpeek - read-only look at the PCIe link of the Wi-Fi chip on Xiaomi munch while its Windows driver starts.
 *
 * A diagnosis aid for docs/pcie-wifi-experiment.md, not part of a normal installation.  It is started by hand,
 * watches for a few seconds, writes C:\munch-peek\munch-peek.log and does nothing more until it is stopped.
 * Every register block is mapped read-only.  The one write, PeekClearFault, maps its page only for that moment.
 */
#include <ntifs.h>                                // ntddk.h plus ZwFlushBuffersFile
#include <ntstrsafe.h>
#include "peekcore.h"

#define POOL_TAG        'keeP'
#define LOG_CAPACITY    (512 * 1024)
#define LINE_CAPACITY   256
#define IMAGE_ADDRESS   0xFFE34000ULL             // where the Wi-Fi driver puts its image, the same in every trace
#define IMAGE_SIZE      0x40000                   // what it asks the chip to load
#define TICK_100NS      10000                     // 1 ms

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD PeekUnload;
KSTART_ROUTINE PeekThread;

typedef struct {
    ULONG64 Address;
    ULONG   Size;
} WINDOW;

static const WINDOW mWindows[RegionCount] = {
    { 0x00100000, 0x91000 },                      // RegionGcc
    { 0x01C00000, 0x3000 },                       // RegionParf
    { 0x60000000, 0x1000 },                       // RegionRootPort
    { 0x60100000, 0x1000 },                       // RegionChip
    { 0x15000000, 0x100000 },                     // RegionSmmu
};

static PUCHAR        mMapped[RegionCount];
static PULONG        mFile;                       // the firmware file as installed
static PULONG        mCopy;                       // what RAM holds
static PCHAR         mLog;
static ULONG         mLogLength;
static ULONG         mLogWritten;
static HANDLE        mLogFile;
static PETHREAD      mThread;
static volatile LONG mStop;

U32 PeekRead(PEEK_REGION Region, U32 Offset)
{
    if ((Offset & 3) != 0 || Offset > mWindows[Region].Size - 4) {
        PeekLog("bad offset %x in region %d\n", Offset, (int)Region);
        return 0xFFFFFFFF;
    }
    return READ_REGISTER_ULONG((PULONG)(mMapped[Region] + Offset));
}

void PeekClearFault(U32 Offset, U32 Value)
{
    PHYSICAL_ADDRESS Address;
    PUCHAR           Page;

    if ((Offset & 3) != 0 || Offset > mWindows[RegionSmmu].Size - 4) {
        PeekLog("bad fault register %x\n", Offset);
        return;
    }
    Address.QuadPart = mWindows[RegionSmmu].Address + (Offset & ~(PAGE_SIZE - 1));
    Page = MmMapIoSpaceEx(Address, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (Page == NULL) {
        PeekLog("cannot map the fault register\n");
        return;
    }
    WRITE_REGISTER_ULONG((PULONG)(Page + (Offset & (PAGE_SIZE - 1))), Value);
    MmUnmapIoSpace(Page, PAGE_SIZE);
}

void PeekLog(const char *Format, ...)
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

void PeekFlush(void)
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

int PeekCompareMemory(PEEK_MEMORY *Result)
{
    MM_COPY_ADDRESS Source;
    SIZE_T          Copied = 0;
    ULONG           I;

    RtlZeroMemory(Result, sizeof(*Result));
    if (mFile == NULL) {
        return 0;
    }
    Source.PhysicalAddress.QuadPart = IMAGE_ADDRESS;
    if (!NT_SUCCESS(MmCopyMemory(mCopy, Source, IMAGE_SIZE, MM_COPY_MEMORY_PHYSICAL, &Copied)) || Copied != IMAGE_SIZE) {
        return 0;
    }
    for (I = 0; I < IMAGE_SIZE / 4; I++) {
        if (mCopy[I] == mFile[I]) {
            continue;
        }
        if (Result->Different++ == 0) {
            Result->FirstOffset = I * 4;
            Result->FirstFound = mCopy[I];
            Result->FirstExpected = mFile[I];
        }
        Result->LastOffset = I * 4;
    }
    return 1;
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

static void ReadFirmwareFile(void)
{
    HANDLE          Handle;
    IO_STATUS_BLOCK Io;
    LARGE_INTEGER   Offset;
    NTSTATUS        Status;

    mFile = ExAllocatePool2(POOL_FLAG_NON_PAGED, IMAGE_SIZE, POOL_TAG);
    mCopy = ExAllocatePool2(POOL_FLAG_NON_PAGED, IMAGE_SIZE, POOL_TAG);
    Status = STATUS_INSUFFICIENT_RESOURCES;
    if (mFile != NULL && mCopy != NULL) {
        Status = OpenFile(L"\\SystemRoot\\System32\\drivers\\wlanfw20.mbn", GENERIC_READ, FILE_OPEN, 0, &Handle);
        if (NT_SUCCESS(Status)) {
            Offset.QuadPart = 0;
            Status = ZwReadFile(Handle, NULL, NULL, NULL, &Io, mFile, IMAGE_SIZE, &Offset, NULL);
            if (NT_SUCCESS(Status) && Io.Information != IMAGE_SIZE) {
                Status = STATUS_END_OF_FILE;
            }
            ZwClose(Handle);
        }
    }
    PeekLog("firmware file: %08x\n", (U32)Status);
    if (!NT_SUCCESS(Status) && mFile != NULL) {
        ExFreePoolWithTag(mFile, POOL_TAG);
        mFile = NULL;                             // PeekCompareMemory then does nothing
    }
}

static U64 NowMicroseconds(PLARGE_INTEGER Counter)
{
    LARGE_INTEGER Frequency;

    *Counter = KeQueryPerformanceCounter(&Frequency);
    return (U64)(Counter->QuadPart / Frequency.QuadPart) * 1000000 +
           (U64)(Counter->QuadPart % Frequency.QuadPart) * 1000000 / Frequency.QuadPart;
}

_Use_decl_annotations_
VOID PeekThread(PVOID Context)
{
    LARGE_INTEGER Counter;
    LARGE_INTEGER Delay;
    U64           Now;
    ULONG         Ticks = 0;

    UNREFERENCED_PARAMETER(Context);
    ReadFirmwareFile();
    ExSetTimerResolution(TICK_100NS, TRUE);
    Delay.QuadPart = -TICK_100NS;

    // The raw counter is also the clock of the Wi-Fi driver's trace, so the two logs can be lined up.
    Now = NowMicroseconds(&Counter);
    PeekLog("start: counter %I64d\n", Counter.QuadPart);
    PeekStart(Now);
    while (!mStop && PeekTick(NowMicroseconds(&Counter))) {
        Ticks++;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }
    PeekLog("end: counter %I64d, %u samples%s\n", Counter.QuadPart, Ticks, mStop ? ", stopped early" : "");
    PeekFlush();
    ExSetTimerResolution(0, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static void Cleanup(void)
{
    ULONG I;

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
    if (mCopy != NULL) {
        ExFreePoolWithTag(mCopy, POOL_TAG);
        mCopy = NULL;
    }
    if (mLog != NULL) {
        ExFreePoolWithTag(mLog, POOL_TAG);
        mLog = NULL;
    }
}

_Use_decl_annotations_
VOID PeekUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    InterlockedExchange(&mStop, 1);
    KeWaitForSingleObject(mThread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(mThread);
    Cleanup();
}

static NTSTATUS Prepare(void)
{
    PHYSICAL_ADDRESS Address;
    ULONG            I;

    mLog = ExAllocatePool2(POOL_FLAG_NON_PAGED, LOG_CAPACITY, POOL_TAG);
    if (mLog == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    for (I = 0; I < RegionCount; I++) {
        Address.QuadPart = mWindows[I].Address;
        mMapped[I] = MmMapIoSpaceEx(Address, mWindows[I].Size, PAGE_READONLY | PAGE_NOCACHE);
        if (mMapped[I] == NULL) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    // The script creates the folder.  Without a log there is no point in running.
    return OpenFile(L"\\??\\C:\\munch-peek\\munch-peek.log", FILE_GENERIC_WRITE, FILE_OVERWRITE_IF, FILE_WRITE_THROUGH,
                    &mLogFile);
}

static NTSTATUS StartThread(void)
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE            Handle;
    NTSTATUS          Status;

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, PeekThread, NULL);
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
    DriverObject->DriverUnload = PeekUnload;
    return STATUS_SUCCESS;
}
