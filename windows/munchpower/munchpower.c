/*
 * munchpower - watches how Windows turns Xiaomi munch off.  This version only takes notes.
 *
 * Just before power-off Windows makes the firmware call MEM_PROTECT.  The phone refuses it and Windows stops with
 * INTERNAL_POWER_ERROR (0xA0), see docs/hibernation-investigation.md.  Right before that call Windows runs the
 * functions registered with PowerShutdownNotification.  A later version could turn the phone off or restart it there.
 * This one records what it would have done and lets Windows go on, so the crash still happens and the record is
 * stored in the crash dump.
 */
#include <ntddk.h>
#include <wdf.h>
#include "powercore.h"

// Input of ZwPowerInformation(PowerShutdownNotification).  Not documented; read from ntoskrnl.exe 26100.1742.
// Windows calls both functions without checking for NULL.
typedef VOID SHUTDOWN_NOTIFICATION(PVOID Context);

typedef struct {
    SHUTDOWN_NOTIFICATION *Prepare;               // while the hibernation image is prepared
    SHUTDOWN_NOTIFICATION *PowerOff;              // everything is written, power-off is next
    PVOID                  Context;
} SHUTDOWN_NOTIFICATION_INPUT;

C_ASSERT(sizeof(SHUTDOWN_NOTIFICATION_INPUT) == 24);
C_ASSERT(PowerShutdownNotification == 39);
C_ASSERT((int)PowerActionHibernate == (int)ActionHibernate);
C_ASSERT((int)PowerActionShutdown == (int)ActionShutdown);
C_ASSERT((int)PowerActionShutdownReset == (int)ActionShutdownReset);
C_ASSERT((int)PowerActionShutdownOff == (int)ActionShutdownOff);

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD PowerDeviceAdd;
EVT_WDF_DEVICE_D0_ENTRY PowerD0Entry;
EVT_WDF_DEVICE_D0_EXIT PowerD0Exit;
EVT_WDF_DRIVER_UNLOAD PowerUnload;
KBUGCHECK_REASON_CALLBACK_ROUTINE PowerAddToDump;
static SHUTDOWN_NOTIFICATION OnPrepare;
static SHUTDOWN_NOTIFICATION OnPowerOff;

// {5C0B7A1E-3D52-4E8B-9F46-6D756E636870}
static const GUID mDumpGuid = { 0x5c0b7a1e, 0x3d52, 0x4e8b, { 0x9f, 0x46, 0x6d, 0x75, 0x6e, 0x63, 0x68, 0x70 } };

static POWER_RECORD                     mRecord;
static KBUGCHECK_REASON_CALLBACK_RECORD mDumpRecord;

// Both run very late, possibly with interrupts off: touch only mRecord.
static VOID OnPrepare(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    PowerPrepare(&mRecord);
}

static VOID OnPowerOff(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    (void)PowerAboutToTurnOff(&mRecord, KeGetCurrentIrql());
}

_Use_decl_annotations_
VOID PowerAddToDump(KBUGCHECK_CALLBACK_REASON Reason, PKBUGCHECK_REASON_CALLBACK_RECORD Record,
                    PVOID ReasonSpecificData, ULONG ReasonSpecificDataLength)
{
    PKBUGCHECK_SECONDARY_DUMP_DATA Data = ReasonSpecificData;

    UNREFERENCED_PARAMETER(Record);
    if (Reason != KbCallbackSecondaryDumpData || ReasonSpecificDataLength < sizeof(*Data) ||
        Data->MaximumAllowed < sizeof(mRecord)) {
        return;
    }
    Data->Guid = mDumpGuid;
    Data->OutBuffer = &mRecord;
    Data->OutBufferLength = sizeof(mRecord);
}

_Use_decl_annotations_
NTSTATUS PowerD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(PreviousState);
    PowerDeviceOn(&mRecord);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS PowerD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    UNREFERENCED_PARAMETER(TargetState);
    PowerDeviceOff(&mRecord, (U32)WdfDeviceGetSystemPowerAction(Device));
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS PowerDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS Callbacks;
    WDFDEVICE                    Device;

    UNREFERENCED_PARAMETER(Driver);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Callbacks);
    Callbacks.EvtDeviceD0Entry = PowerD0Entry;
    Callbacks.EvtDeviceD0Exit = PowerD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &Callbacks);
    return WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &Device);
}

// OnPrepare and OnPowerOff stay registered: the way to remove them is not understood well enough.  They use nothing
// that goes away here, and the reference taken in DriverEntry keeps their code in memory until Windows restarts.
_Use_decl_annotations_
VOID PowerUnload(WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    KeDeregisterBugCheckReasonCallback(&mDumpRecord);
}

_Use_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    SHUTDOWN_NOTIFICATION_INPUT Input = { OnPrepare, OnPowerOff, NULL };
    WDF_DRIVER_CONFIG           Config;
    NTSTATUS                    Status;

    PowerInit(&mRecord);
    WDF_DRIVER_CONFIG_INIT(&Config, PowerDeviceAdd);
    Config.EvtDriverUnload = PowerUnload;
    Status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    KeInitializeCallbackRecord(&mDumpRecord);
    if (!KeRegisterBugCheckReasonCallback(&mDumpRecord, PowerAddToDump, KbCallbackSecondaryDumpData,
                                          (PUCHAR)"munchpower")) {
        return STATUS_UNSUCCESSFUL;               // without the record this version has no use
    }

    // Last, because it cannot be undone.
    ObReferenceObject(DriverObject);
    Status = ZwPowerInformation(PowerShutdownNotification, &Input, sizeof(Input), NULL, 0);
    if (!NT_SUCCESS(Status)) {
        ObDereferenceObject(DriverObject);
        KeDeregisterBugCheckReasonCallback(&mDumpRecord);
    }
    return Status;
}
