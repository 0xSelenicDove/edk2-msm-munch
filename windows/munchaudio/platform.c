/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* platform - see platform.h */
#include "platform.h"

#include <ntstrsafe.h>

#define PATH_CHARS     128
#define MAX_FILE_SIZE  0x02000000

static volatile UCHAR *Map(ULONG64 Address, SIZE_T Size, ULONG Protection)
{
    PHYSICAL_ADDRESS Physical;

    Physical.QuadPart = (LONGLONG)Address;
    return MmMapIoSpaceEx(Physical, Size, Protection);
}

volatile UCHAR *MapDevice(ULONG64 Address, SIZE_T Size)
{
    return Map(Address, Size, PAGE_READWRITE | PAGE_NOCACHE);
}

volatile UCHAR *MapReservedRam(ULONG64 Address, SIZE_T Size)
{
    return Map(Address, Size, PAGE_READWRITE | PAGE_WRITECOMBINE);
}

void Unmap(volatile UCHAR *Base, SIZE_T Size)
{
    if (Base != NULL) {
        MmUnmapIoSpace((PVOID)Base, Size);
    }
}

ULONG RegRead(volatile UCHAR *Base, ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Offset));
}

void RegWrite(volatile UCHAR *Base, ULONG Offset, ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Base + Offset), Value);
}

void TakeLock(EX_PUSH_LOCK *Lock)
{
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(Lock);
}

void GiveLock(EX_PUSH_LOCK *Lock)
{
    ExReleasePushLockExclusive(Lock);
    KeLeaveCriticalRegion();
}

void SleepMs(ULONG Ms)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL * Ms;
    (void)KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

ULONG64 NowMs(void)
{
    return KeQueryInterruptTime() / 10000;
}

static NTSTATUS ReadOpenFile(HANDLE File, PUCHAR *Data, PULONG Length)
{
    FILE_STANDARD_INFORMATION Info;
    IO_STATUS_BLOCK           Io;
    LARGE_INTEGER             Start = { 0 };
    PUCHAR                    Buffer;
    NTSTATUS                  Status;

    Status = ZwQueryInformationFile(File, &Io, &Info, sizeof(Info), FileStandardInformation);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    if (Info.EndOfFile.QuadPart <= 0 || Info.EndOfFile.QuadPart > MAX_FILE_SIZE) {
        return STATUS_FILE_INVALID;
    }
    Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)Info.EndOfFile.QuadPart, MUNCH_AUDIO_TAG);
    if (Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Status = ZwReadFile(File, NULL, NULL, NULL, &Io, Buffer, Info.EndOfFile.LowPart, &Start, NULL);
    if (NT_SUCCESS(Status) && Io.Information != Info.EndOfFile.LowPart) {
        Status = STATUS_END_OF_FILE;
    }
    if (!NT_SUCCESS(Status)) {
        ExFreePoolWithTag(Buffer, MUNCH_AUDIO_TAG);
        return Status;
    }
    *Data = Buffer;
    *Length = Info.EndOfFile.LowPart;
    return STATUS_SUCCESS;
}

NTSTATUS ReadWholeFile(PCWSTR Folder, PCSTR Name, PUCHAR *Data, PULONG Length)
{
    WCHAR             Path[PATH_CHARS];
    UNICODE_STRING    PathString;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK   Io;
    HANDLE            File;
    NTSTATUS          Status;

    Status = RtlStringCchPrintfW(Path, PATH_CHARS, L"%ws\\%hs", Folder, Name);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    RtlInitUnicodeString(&PathString, Path);
    InitializeObjectAttributes(&Attributes, &PathString, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&File, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &Attributes, &Io, NULL,
                          FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    Status = ReadOpenFile(File, Data, Length);
    (void)ZwClose(File);
    return Status;
}
