/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * handsfree - see handsfree.h
 *
 * The requests follow Microsoft's sysvad sample and AppleCentauriHfpAudio (aurora-silicon/Glass, MIT licence).
 */
#include "handsfree.h"
#include <windef.h>
#include <initguid.h>
#include <wdmguid.h>
#include <bthhfpddi.h>
#include "../munchuart/filelog.h"

#define MAX_HEADSETS   8U
#define OPEN_MS        10000U
#define ANSWER_MS      5000U
#define SLICE_MS       50U
#define LEAVE_MS       15000U

typedef struct {
    PFILE_OBJECT   File;                        // NULL: this entry is free
    PDEVICE_OBJECT Device;
    PVOID          Watch;                       // tells when the headset is removed from Windows
    bool           Connected;

    // One request is always waiting for the next change.
    PIRP           Irp;
    BOOL           Immediate;
    BOOL           Answer;
    volatile LONG  Answered;
    KEVENT         Done;

    volatile LONG  Leaving;
    KEVENT         Left;
} HEADSET;

static IO_COMPLETION_ROUTINE               RequestDone;
static IO_COMPLETION_ROUTINE               ChangeDone;
static DRIVER_NOTIFICATION_CALLBACK_ROUTINE HeadsetArrived;
static DRIVER_NOTIFICATION_CALLBACK_ROUTINE HeadsetLeaves;

static HEADSET        mHeadsets[MAX_HEADSETS];
static HEADSET       *mLink;                    // has the open voice link
static WORKER        *mWorker;
static PDRIVER_OBJECT mDriver;
static PVOID          mArrival;
static volatile LONG  mRescan;

/* --- requests --- */

static bool WaitMs(KEVENT *Event, ULONG Ms)
{
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = -10000LL * Ms;
    return KeWaitForSingleObject(Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS RequestDone(PDEVICE_OBJECT Device, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    (void)KeSetEvent((KEVENT *)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;     // we free it
}

// All requests of this interface are METHOD_NEITHER and take plain kernel pointers.
static void Prepare(PIRP Irp, PFILE_OBJECT File, ULONG Code, PVOID In, ULONG InLength, PVOID Out, ULONG OutLength)
{
    PIO_STACK_LOCATION Stack = IoGetNextIrpStackLocation(Irp);

    Irp->RequestorMode = KernelMode;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();
    Irp->UserBuffer = Out;
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    Stack->FileObject = File;
    Stack->Parameters.DeviceIoControl.IoControlCode = Code;
    Stack->Parameters.DeviceIoControl.Type3InputBuffer = In;
    Stack->Parameters.DeviceIoControl.InputBufferLength = InLength;
    Stack->Parameters.DeviceIoControl.OutputBufferLength = OutLength;
}

// Gives up early if this driver has to stop or the headset leaves, unless Finish.
static bool WaitForAnswer(HEADSET *H, KEVENT *Done, ULONG Ms, bool Finish)
{
    ULONG Waited;

    for (Waited = 0; Waited < Ms; Waited += SLICE_MS) {
        if (WaitMs(Done, SLICE_MS)) {
            return true;
        }
        if (!Finish && (WorkerIsStopping(mWorker) || ReadAcquire(&H->Leaving) != 0)) {
            return false;
        }
    }
    return false;
}

static NTSTATUS Ask(HEADSET *H, ULONG Code, PVOID In, ULONG InLength, PVOID Out, ULONG OutLength, ULONG Ms, bool Finish)
{
    PIRP     Irp = IoAllocateIrp(H->Device->StackSize, FALSE);
    KEVENT   Done;
    NTSTATUS Status;

    if (Irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeInitializeEvent(&Done, NotificationEvent, FALSE);
    Prepare(Irp, H->File, Code, In, InLength, Out, OutLength);
    IoSetCompletionRoutine(Irp, RequestDone, &Done, TRUE, TRUE, TRUE);
    (void)IoCallDriver(H->Device, Irp);
    if (!WaitForAnswer(H, &Done, Ms, Finish)) {
        (void)IoCancelIrp(Irp);
        (void)KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
    }
    Status = Irp->IoStatus.Status;
    IoFreeIrp(Irp);
    return Status;
}

/* --- one headset --- */

_Use_decl_annotations_
static NTSTATUS ChangeDone(PDEVICE_OBJECT Device, PIRP Irp, PVOID Context)
{
    HEADSET *H = Context;

    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    WriteRelease(&H->Answered, 1);
    WorkerWake(mWorker);
    (void)KeSetEvent(&H->Done, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static void WaitForChange(HEADSET *H)
{
    IoReuseIrp(H->Irp, STATUS_NOT_SUPPORTED);
    KeClearEvent(&H->Done);
    WriteRelease(&H->Answered, 0);
    H->Immediate = FALSE;
    H->Answer = FALSE;
    Prepare(H->Irp, H->File, IOCTL_BTHHFP_DEVICE_GET_CONNECTION_STATUS_UPDATE, &H->Immediate, sizeof(H->Immediate),
            &H->Answer, sizeof(H->Answer));
    IoSetCompletionRoutine(H->Irp, ChangeDone, H, TRUE, TRUE, TRUE);
    (void)IoCallDriver(H->Device, H->Irp);
}

// Runs in the middle of the removal, which goes on when this returns.  The thread lets go of the headset meanwhile.
_Use_decl_annotations_
static NTSTATUS HeadsetLeaves(PVOID Notification, PVOID Context)
{
    const TARGET_DEVICE_REMOVAL_NOTIFICATION *N = Notification;
    HEADSET                                  *H = Context;

    if (IsEqualGUID(&N->Event, &GUID_TARGET_DEVICE_QUERY_REMOVE) ||
        IsEqualGUID(&N->Event, &GUID_TARGET_DEVICE_REMOVE_COMPLETE)) {
        WriteRelease(&H->Leaving, 1);
        WorkerWake(mWorker);
        (void)WaitMs(&H->Left, LEAVE_MS);
    }
    return STATUS_SUCCESS;
}

static void CloseHeadset(HEADSET *H)
{
    if (mLink == H) {
        HandsfreeCloseLink();
    }
    H->Connected = false;
    if (H->Irp != NULL) {
        (void)IoCancelIrp(H->Irp);              // does nothing if it is done
        (void)KeWaitForSingleObject(&H->Done, Executive, KernelMode, FALSE, NULL);
        IoFreeIrp(H->Irp);
        H->Irp = NULL;
    }
    ObDereferenceObject(H->File);
    (void)KeSetEvent(&H->Left, IO_NO_INCREMENT, FALSE);
    if (H->Watch != NULL) {
        (void)IoUnregisterPlugPlayNotificationEx(H->Watch);     // waits until HeadsetLeaves has returned
        H->Watch = NULL;
    }
    H->File = NULL;
}

static NTSTATUS StartHeadset(HEADSET *H)
{
    BTHHFP_AUDIO_DEVICE_CAPABILTIES Capabilities;
    BOOL                            Now = TRUE;
    BOOL                            Connected = FALSE;
    NTSTATUS                        Status;

    Status = IoRegisterPlugPlayNotification(EventCategoryTargetDeviceChange, 0, H->File, mDriver, HeadsetLeaves, H,
                                            &H->Watch);
    if (!NT_SUCCESS(Status)) {
        H->Watch = NULL;
        return Status;
    }
    // Narrow band only: the chip then converts between the air and plain samples itself.
    BTHHFP_AUDIO_DEVICE_CAPABILTIES_INIT(&Capabilities);
    Capabilities.Supports16kHzSampling = FALSE;
    Status = Ask(H, IOCTL_BTHHFP_DEVICE_INDICATE_AUDIO_DEVICE_CAPABILITIES, &Capabilities, sizeof(Capabilities), NULL,
                 0, ANSWER_MS, false);
    if (NT_SUCCESS(Status)) {
        Status = Ask(H, IOCTL_BTHHFP_DEVICE_GET_CONNECTION_STATUS_UPDATE, &Now, sizeof(Now), &Connected,
                     sizeof(Connected), ANSWER_MS, false);
    }
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    H->Irp = IoAllocateIrp(H->Device->StackSize, FALSE);
    if (H->Irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    H->Connected = Connected != FALSE;
    WaitForChange(H);
    return STATUS_SUCCESS;
}

/* --- all headsets --- */

static HEADSET *FreeEntry(const DEVICE_OBJECT *Device)
{
    HEADSET *Free = NULL;
    ULONG    I;

    for (I = 0; I < MAX_HEADSETS; I++) {
        if (mHeadsets[I].File == NULL) {
            Free = &mHeadsets[I];
        } else if (mHeadsets[I].Device == Device) {
            return NULL;                        // known already
        }
    }
    return Free;
}

static void AddHeadset(PCWSTR Name)
{
    UNICODE_STRING String;
    PFILE_OBJECT   File;
    PDEVICE_OBJECT Device;
    HEADSET       *H;
    NTSTATUS       Status;

    RtlInitUnicodeString(&String, Name);
    Status = IoGetDeviceObjectPointer(&String, FILE_READ_DATA | FILE_WRITE_DATA, &File, &Device);
    if (!NT_SUCCESS(Status)) {
        LogF("headset: cannot open, status 0x%08x", Status);
        return;
    }
    H = FreeEntry(Device);
    if (H == NULL) {
        ObDereferenceObject(File);
        return;
    }
    RtlZeroMemory(H, sizeof(*H));
    KeInitializeEvent(&H->Done, NotificationEvent, FALSE);
    KeInitializeEvent(&H->Left, NotificationEvent, FALSE);
    H->File = File;
    H->Device = Device;
    Status = StartHeadset(H);
    LogF("headset %d: status 0x%08x, %s", (int)(H - mHeadsets), Status, H->Connected ? "connected" : "not connected");
    if (!NT_SUCCESS(Status)) {
        CloseHeadset(H);
    }
}

static void Rescan(void)
{
    PZZWSTR  Names;
    PWSTR    Next;
    NTSTATUS Status = IoGetDeviceInterfaces(&GUID_DEVINTERFACE_BLUETOOTH_HFP_SCO_HCIBYPASS, NULL, 0, &Names);

    if (!NT_SUCCESS(Status)) {
        LogF("headset: cannot list, status 0x%08x", Status);
        return;
    }
    for (Next = Names; *Next != 0 && !WorkerIsStopping(mWorker); Next += wcslen(Next) + 1) {
        AddHeadset(Next);
    }
    ExFreePool(Names);
}

static void TakeAnswer(HEADSET *H)
{
    NTSTATUS Status;

    (void)KeWaitForSingleObject(&H->Done, Executive, KernelMode, FALSE, NULL);
    Status = H->Irp->IoStatus.Status;
    if (!NT_SUCCESS(Status)) {
        LogF("headset %d: gone, status 0x%08x", (int)(H - mHeadsets), Status);
        CloseHeadset(H);
        return;
    }
    H->Connected = H->Answer != FALSE;
    LogF("headset %d: %s", (int)(H - mHeadsets), H->Connected ? "connected" : "not connected");
    WaitForChange(H);
}

void HandsfreeUpdate(void)
{
    ULONG I;

    if (InterlockedExchange(&mRescan, 0) != 0) {
        Rescan();
    }
    for (I = 0; I < MAX_HEADSETS; I++) {
        HEADSET *H = &mHeadsets[I];

        if (H->File != NULL && ReadAcquire(&H->Leaving) != 0) {
            LogF("headset %lu: removed", I);
            CloseHeadset(H);
        } else if (H->File != NULL && ReadAcquire(&H->Answered) != 0) {
            TakeAnswer(H);
        }
    }
}

void HandsfreeLetGo(void)
{
    ULONG I;

    for (I = 0; I < MAX_HEADSETS; I++) {
        if (mHeadsets[I].File != NULL) {
            CloseHeadset(&mHeadsets[I]);
        }
    }
    (void)InterlockedExchange(&mRescan, 1);
}

static HEADSET *ConnectedHeadset(void)
{
    ULONG I;

    for (I = 0; I < MAX_HEADSETS; I++) {
        if (mHeadsets[I].File != NULL && mHeadsets[I].Connected) {
            return &mHeadsets[I];
        }
    }
    return NULL;
}

bool HandsfreeIsConnected(void)
{
    return ConnectedHeadset() != NULL;
}

/* --- the voice link --- */

bool HandsfreeOpenLink(void)
{
    HEADSET *H = ConnectedHeadset();
    NTSTATUS Status;

    if (H == NULL || mLink != NULL) {
        return false;
    }
    Status = Ask(H, IOCTL_BTHHFP_STREAM_OPEN, NULL, 0, NULL, 0, OPEN_MS, false);
    LogF("headset %d: voice link %s, status 0x%08x", (int)(H - mHeadsets), NT_SUCCESS(Status) ? "OPEN" : "not opened",
         Status);
    if (NT_SUCCESS(Status)) {
        mLink = H;
    }
    return mLink != NULL;
}

bool HandsfreeLinkIsOpen(void)
{
    return mLink != NULL;
}

void HandsfreeCloseLink(void)
{
    HEADSET *H = mLink;

    if (H != NULL) {
        mLink = NULL;
        LogF("headset %d: voice link closed, status 0x%08x", (int)(H - mHeadsets),
             Ask(H, IOCTL_BTHHFP_STREAM_CLOSE, NULL, 0, NULL, 0, ANSWER_MS, true));
    }
}

/* --- start and stop --- */

_Use_decl_annotations_
static NTSTATUS HeadsetArrived(PVOID Notification, PVOID Context)
{
    UNREFERENCED_PARAMETER(Notification);
    UNREFERENCED_PARAMETER(Context);
    (void)InterlockedExchange(&mRescan, 1);
    WorkerWake(mWorker);
    return STATUS_SUCCESS;
}

NTSTATUS HandsfreeOpen(PDRIVER_OBJECT Driver, WORKER *Worker)
{
    mDriver = Driver;
    mWorker = Worker;
    mLink = NULL;
    mRescan = 1;
    return IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange, 0,
                                          (PVOID)&GUID_DEVINTERFACE_BLUETOOTH_HFP_SCO_HCIBYPASS, Driver, HeadsetArrived,
                                          NULL, &mArrival);
}

void HandsfreeClose(void)
{
    if (mArrival != NULL) {
        (void)IoUnregisterPlugPlayNotificationEx(mArrival);
        mArrival = NULL;
    }
}
