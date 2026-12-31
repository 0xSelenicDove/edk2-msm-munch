/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * munchhfp - Bluetooth headset microphone test on Xiaomi munch.  Started by hand, runs once.
 *
 * Windows' hands-free driver offers one interface for each paired headset to the driver of the audio hardware (HFP
 * "HCI bypass").  This driver takes that place: it asks for a voice link three times, for some seconds each.  munchuart
 * watches the voice packets and sends them back to the headset.  Log: C:\Windows\Temp\munch-hfp.log.
 *
 * The sequence follows Microsoft's sysvad sample and AppleCentauriHfpAudio (aurora-silicon/Glass, MIT licence).
 */
#include <ntddk.h>
#include <windef.h>
#include <initguid.h>
#include <bthhfpddi.h>
#include "../munchuart/filelog.h"

#define LINKS             3
#define LINK_MS           8000
#define PAUSE_MS          2000
#define ANSWER_MS         5000
#define OPEN_MS           30000
#define NAME_CHARS        24U                       // the rest of the name holds the headset's address

DRIVER_INITIALIZE     DriverEntry;
DRIVER_UNLOAD         HfpTestUnload;
KSTART_ROUTINE        HfpTestThread;
IO_COMPLETION_ROUTINE RequestDone;

static PETHREAD mThread;
static KEVENT   mStop;

/* --- requests --- */

_Use_decl_annotations_
NTSTATUS RequestDone(PDEVICE_OBJECT Device, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    (void)KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;         // Ask frees it
}

static BOOLEAN WaitMs(PKEVENT Event, LONG Ms)
{
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = -10000LL * Ms;
    return KeWaitForSingleObject(Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_SUCCESS;
}

// All requests of this interface are METHOD_NEITHER and take plain kernel pointers.
static NTSTATUS Ask(PFILE_OBJECT File, const char *What, ULONG Code, PVOID In, ULONG InLength, PVOID Out,
                    ULONG OutLength, LONG TimeoutMs)
{
    PDEVICE_OBJECT     Device = IoGetRelatedDeviceObject(File);
    PIRP               Irp = IoAllocateIrp(Device->StackSize, FALSE);
    PIO_STACK_LOCATION Stack;
    KEVENT             Done;
    NTSTATUS           Status;

    if (Irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeInitializeEvent(&Done, NotificationEvent, FALSE);
    Irp->RequestorMode = KernelMode;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();
    Irp->UserBuffer = Out;
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    Stack->FileObject = File;
    Stack->Parameters.DeviceIoControl.IoControlCode = Code;
    Stack->Parameters.DeviceIoControl.Type3InputBuffer = In;
    Stack->Parameters.DeviceIoControl.InputBufferLength = InLength;
    Stack->Parameters.DeviceIoControl.OutputBufferLength = OutLength;
    IoSetCompletionRoutine(Irp, RequestDone, &Done, TRUE, TRUE, TRUE);
    (void)IoCallDriver(Device, Irp);
    if (!WaitMs(&Done, TimeoutMs)) {
        LogF("%s: no answer, cancelled", What);
        (void)IoCancelIrp(Irp);
        (void)KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
    }
    Status = Irp->IoStatus.Status;
    LogF("%s: status 0x%08x, %lu bytes", What, Status, (ULONG)Irp->IoStatus.Information);
    IoFreeIrp(Irp);
    return Status;
}

/* --- the test --- */

static void OpenLinks(PFILE_OBJECT File)
{
    int I;

    for (I = 1; I <= LINKS; I++) {
        NTSTATUS Status = Ask(File, "open voice link", IOCTL_BTHHFP_STREAM_OPEN, NULL, 0, NULL, 0, OPEN_MS);

        LogF("result: voice link %d %s", I, NT_SUCCESS(Status) ? "OPEN" : "not opened");
        if (NT_SUCCESS(Status)) {
            (void)WaitMs(&mStop, LINK_MS);
            (void)Ask(File, "close voice link", IOCTL_BTHHFP_STREAM_CLOSE, NULL, 0, NULL, 0, ANSWER_MS);
        }
        if (WaitMs(&mStop, PAUSE_MS)) {
            return;
        }
    }
}

// Returns TRUE if the headset was connected.
static BOOLEAN TestHeadset(PFILE_OBJECT File)
{
    BTHHFP_AUDIO_DEVICE_CAPABILTIES Capabilities;
    BOOL                            Immediate = TRUE;
    BOOL                            Connected = FALSE;
    NTSTATUS                        Status;

    // Narrow band only: the chip then converts between the air and plain samples itself.
    BTHHFP_AUDIO_DEVICE_CAPABILTIES_INIT(&Capabilities);
    Capabilities.Supports16kHzSampling = FALSE;
    (void)Ask(File, "narrow band", IOCTL_BTHHFP_DEVICE_INDICATE_AUDIO_DEVICE_CAPABILITIES, &Capabilities,
              sizeof(Capabilities), NULL, 0, ANSWER_MS);
    Status = Ask(File, "is it connected", IOCTL_BTHHFP_DEVICE_GET_CONNECTION_STATUS_UPDATE, &Immediate,
                 sizeof(Immediate), &Connected, sizeof(Connected), ANSWER_MS);
    if (!NT_SUCCESS(Status) || !Connected) {
        LogF("result: headset not connected");
        return FALSE;
    }
    LogF("result: headset CONNECTED");
    OpenLinks(File);
    return TRUE;
}

static BOOLEAN TestInterface(PUNICODE_STRING Name)
{
    UNICODE_STRING Start = *Name;
    PFILE_OBJECT   File;
    PDEVICE_OBJECT Device;
    NTSTATUS       Status;
    BOOLEAN        Connected;

    Start.Length = (USHORT)min(Start.Length, NAME_CHARS * sizeof(WCHAR));
    Status = IoGetDeviceObjectPointer(Name, FILE_READ_DATA | FILE_WRITE_DATA, &File, &Device);
    LogF("interface %wZ...: status 0x%08x", &Start, Status);
    if (!NT_SUCCESS(Status)) {
        return FALSE;
    }
    Connected = TestHeadset(File);
    ObDereferenceObject(File);
    return Connected;
}

static void TestAll(void)
{
    PZZWSTR  Names;
    PWSTR    Next;
    ULONG    Count = 0;
    BOOLEAN  Connected = FALSE;
    NTSTATUS Status = IoGetDeviceInterfaces(&GUID_DEVINTERFACE_BLUETOOTH_HFP_SCO_HCIBYPASS, NULL, 0, &Names);

    if (!NT_SUCCESS(Status)) {
        LogF("result: cannot list the headsets, status 0x%08x", Status);
        return;
    }
    for (Next = Names; *Next != 0 && !Connected && KeReadStateEvent(&mStop) == 0; Next += wcslen(Next) + 1) {
        UNICODE_STRING Name;

        RtlInitUnicodeString(&Name, Next);
        Count++;
        Connected = TestInterface(&Name);
    }
    ExFreePool(Names);
    LogF("result: %lu hands-free interfaces looked at", Count);
}

/* --- driver --- */

_Use_decl_annotations_
VOID HfpTestThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    LogF("munchhfp: start");
    TestAll();
    LogF("result: finished");
    (void)PsTerminateSystemThread(STATUS_SUCCESS);
}

_Use_decl_annotations_
VOID HfpTestUnload(PDRIVER_OBJECT Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    (void)KeSetEvent(&mStop, IO_NO_INCREMENT, FALSE);
    (void)KeWaitForSingleObject(mThread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(mThread);
}

_Use_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE            Thread;
    NTSTATUS          Status;

    UNREFERENCED_PARAMETER(RegistryPath);
    KeInitializeEvent(&mStop, NotificationEvent, FALSE);
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, SYNCHRONIZE, &Attributes, NULL, NULL, HfpTestThread, NULL);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    // Cannot fail: the handle is ours, valid and has the right access.
    NT_VERIFY(NT_SUCCESS(ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&mThread,
                                                   NULL)));
    (void)ZwClose(Thread);
    Driver->DriverUnload = HfpTestUnload;
    return STATUS_SUCCESS;
}
