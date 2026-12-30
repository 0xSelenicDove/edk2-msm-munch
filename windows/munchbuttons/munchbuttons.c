/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * munchbuttons - the volume keys of Xiaomi munch as a HID volume control.
 *
 * Their interrupts end up at the ACPI power button device (power_button.asl), so this driver asks the PMIC 50 times per
 * second instead, but only while the screen is on.
 */
#include <initguid.h>
#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include "buttoncore.h"

#define POLL_MS           20U
#define TOLERANCE_MS      5U
#define REPORT_ID         1U
#define DISPLAY_OFF       0U

typedef struct {
    VHFHANDLE       Vhf;
    WDFTIMER        Timer;
    PVOID           DisplaySetting;
    volatile UCHAR *Core;
    volatile UCHAR *Observer;
    BUTTONS         Buttons;
} DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, GetContext)

DRIVER_INITIALIZE                DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD        EvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE  EvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE  EvtReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY          EvtD0Entry;
EVT_WDF_DEVICE_D0_EXIT           EvtD0Exit;
EVT_WDF_OBJECT_CONTEXT_CLEANUP   EvtCleanup;
EVT_WDF_TIMER                    EvtTimer;
POWER_SETTING_CALLBACK           DisplayChanged;

static const UCHAR mReportDescriptor[] = {
    0x05, 0x0C,         // Usage Page (Consumer)
    0x09, 0x01,         // Usage (Consumer Control)
    0xA1, 0x01,         // Collection (Application)
    0x85, REPORT_ID,    //   Report ID
    0x15, 0x00,         //   Logical Minimum (0)
    0x25, 0x01,         //   Logical Maximum (1)
    0x75, 0x01,         //   Report Size (1)
    0x95, 0x02,         //   Report Count (2)
    0x09, 0xE9,         //   Usage (Volume Increment): BUTTON_VOLUME_UP
    0x09, 0xEA,         //   Usage (Volume Decrement): BUTTON_VOLUME_DOWN
    0x81, 0x02,         //   Input (Data, Variable, Absolute)
    0x95, 0x06,         //   Report Count (6)
    0x81, 0x03,         //   Input (Constant)
    0xC0                // End Collection
};

/* --- registers --- */

static volatile ULONG *RegisterAt(const DEVICE_CONTEXT *Context, uint32_t Address)
{
    return (volatile ULONG *)(Address >= ARB_OBSERVER_BASE ? Context->Observer + (Address - ARB_OBSERVER_BASE)
                                                           : Context->Core + (Address - ARB_CORE_BASE));
}

static uint32_t ReadRegister(void *Context, uint32_t Address)
{
    return READ_REGISTER_ULONG(RegisterAt(Context, Address));
}

static void WriteRegister(void *Context, uint32_t Address, uint32_t Value)
{
    WRITE_REGISTER_ULONG(RegisterAt(Context, Address), Value);
}

static void WaitShortly(void *Context)
{
    UNREFERENCED_PARAMETER(Context);
    KeStallExecutionProcessor(1);
}

static BUTTON_IO ButtonIo(DEVICE_CONTEXT *Context)
{
    BUTTON_IO Io = { Context, ReadRegister, WriteRegister, WaitShortly };

    return Io;
}

static volatile UCHAR *Map(ULONG Address, ULONG Size)
{
    PHYSICAL_ADDRESS Physical;

    Physical.QuadPart = Address;
    return MmMapIoSpaceEx(Physical, Size, PAGE_READWRITE | PAGE_NOCACHE);
}

/* --- keys --- */

static void Report(DEVICE_CONTEXT *Context)
{
    UCHAR           Data[2] = { REPORT_ID, Context->Buttons.Pressed };
    HID_XFER_PACKET Packet = { Data, sizeof(Data), REPORT_ID };

    (void)VhfReadReportSubmit(Context->Vhf, &Packet);
}

_Use_decl_annotations_
VOID EvtTimer(WDFTIMER Timer)
{
    DEVICE_CONTEXT *Context = GetContext(WdfTimerGetParentObject(Timer));
    BUTTON_IO       Io = ButtonIo(Context);

    if (ButtonsPoll(&Context->Buttons, &Io)) {
        Report(Context);
    }
}

// Windows calls this once at registration and then after every change.
_Use_decl_annotations_
NTSTATUS DisplayChanged(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Argument)
{
    DEVICE_CONTEXT *Context = Argument;

    UNREFERENCED_PARAMETER(SettingGuid);
    if (ValueLength != sizeof(ULONG)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (*(PULONG)Value != DISPLAY_OFF) {
        (void)WdfTimerStart(Context->Timer, WDF_REL_TIMEOUT_IN_MS(POLL_MS));
        return STATUS_SUCCESS;
    }
    (void)WdfTimerStop(Context->Timer, TRUE);
    if (ButtonsReset(&Context->Buttons)) {
        Report(Context);                        // or Windows would go on turning the volume
    }
    return STATUS_SUCCESS;
}

/* --- device --- */

_Use_decl_annotations_
NTSTATUS EvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Translated)
{
    DEVICE_CONTEXT *Context = GetContext(Device);
    BUTTON_IO       Io = ButtonIo(Context);

    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Translated);
    Context->Core = Map(ARB_CORE_BASE, ARB_CORE_SIZE);
    Context->Observer = Map(ARB_OBSERVER_BASE, ARB_OBSERVER_SIZE);
    if (Context->Core == NULL || Context->Observer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return ButtonsFind(&Context->Buttons, &Io) ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
}

_Use_decl_annotations_
NTSTATUS EvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Translated)
{
    DEVICE_CONTEXT *Context = GetContext(Device);

    UNREFERENCED_PARAMETER(Translated);
    if (Context->Core != NULL) {
        MmUnmapIoSpace((PVOID)Context->Core, ARB_CORE_SIZE);
        Context->Core = NULL;
    }
    if (Context->Observer != NULL) {
        MmUnmapIoSpace((PVOID)Context->Observer, ARB_OBSERVER_SIZE);
        Context->Observer = NULL;
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS EvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    DEVICE_CONTEXT *Context = GetContext(Device);
    NTSTATUS        Status = STATUS_SUCCESS;

    if (PreviousState == WdfPowerDeviceD3Final) {
        Status = VhfStart(Context->Vhf);
    }
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    return PoRegisterPowerSettingCallback(WdfDeviceWdmGetDeviceObject(Device), &GUID_CONSOLE_DISPLAY_STATE,
                                          DisplayChanged, Context, &Context->DisplaySetting);
}

_Use_decl_annotations_
NTSTATUS EvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    DEVICE_CONTEXT *Context = GetContext(Device);

    UNREFERENCED_PARAMETER(TargetState);
    if (Context->DisplaySetting != NULL) {
        (void)PoUnregisterPowerSettingCallback(Context->DisplaySetting);
        Context->DisplaySetting = NULL;
    }
    (void)WdfTimerStop(Context->Timer, TRUE);
    (void)ButtonsReset(&Context->Buttons);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID EvtCleanup(WDFOBJECT Device)
{
    DEVICE_CONTEXT *Context = GetContext(Device);

    if (Context->Vhf != NULL) {
        VhfDelete(Context->Vhf, TRUE);
        Context->Vhf = NULL;
    }
}

static NTSTATUS CreateTimer(WDFDEVICE Device, WDFTIMER *Timer)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_TIMER_CONFIG      Config;

    WDF_TIMER_CONFIG_INIT_PERIODIC(&Config, EvtTimer, POLL_MS);
    Config.TolerableDelay = TOLERANCE_MS;
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Device;
    return WdfTimerCreate(&Config, &Attributes, Timer);
}

_Use_decl_annotations_
NTSTATUS EvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS Power;
    WDF_OBJECT_ATTRIBUTES        Attributes;
    VHF_CONFIG                   Config;
    WDFDEVICE                    Device;
    NTSTATUS                     Status;

    UNREFERENCED_PARAMETER(Driver);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Power);
    Power.EvtDevicePrepareHardware = EvtPrepareHardware;
    Power.EvtDeviceReleaseHardware = EvtReleaseHardware;
    Power.EvtDeviceD0Entry = EvtD0Entry;
    Power.EvtDeviceD0Exit = EvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &Power);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, DEVICE_CONTEXT);
    Attributes.EvtCleanupCallback = EvtCleanup;
    Status = WdfDeviceCreate(&DeviceInit, &Attributes, &Device);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    Status = CreateTimer(Device, &GetContext(Device)->Timer);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    VHF_CONFIG_INIT(&Config, WdfDeviceWdmGetDeviceObject(Device), sizeof(mReportDescriptor),
                    (PUCHAR)mReportDescriptor);
    return VhfCreate(&Config, &GetContext(Device)->Vhf);
}

_Use_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    WDF_DRIVER_CONFIG_INIT(&Config, EvtDeviceAdd);
    return WdfDriverCreate(Driver, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
