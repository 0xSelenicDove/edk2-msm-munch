/*
 * munchbtprobe - does the Bluetooth chip of Xiaomi munch answer from inside Windows?
 *
 * A diagnosis driver, not needed for Bluetooth.  It opens the serial port that its ACPI node names
 * (munchuart.sys, through SerCx2 and the resource hub), sets it up as Qualcomm's Bluetooth driver
 * does, sends HCI Reset and the Qualcomm version request, and writes the answers to
 * \SystemRoot\Temp\munchbtprobe.log.  Then it closes the port and does nothing more.
 *
 * It goes on top of ACPI\MUBT0001, an ID of its own, so that no Bluetooth driver binds to it.  The
 * firmware now names the chip QCOM2571 for Qualcomm's driver, so to use this test, change _HID of
 * BTH0 in AcpiTables/munch/bluetooth.asl to MUBT0001 and rebuild DSDT.aml.
 */

#include <ntddk.h>
#include <wdf.h>
#include <ntddser.h>
#include <ntstrsafe.h>
#define RESHUB_USE_HELPER_ROUTINES
#include <reshub.h>

#include "filelog.h"

#define BAUD                115200
#define REQUEST_TIMEOUT_S   3
#define READ_TOTAL_MS       1000
#define FLOW_LIMIT          0x800       // what Qualcomm's driver passes

#define HCI_COMMAND         0x01
#define HCI_EVENT           0x04
#define HCI_COMMAND_COMPLETE 0x0E
#define EVENT_HEADER        3           // packet type, event code, length
#define EVENT_MAX           (EVENT_HEADER + 255)
#define EVENT_OPCODE        4           // position of the opcode in a "command complete"
#define VERSION_PRODUCT     9           // positions in the answer to the version request
#define VERSION_PATCH       13
#define VERSION_ROM         15
#define VERSION_SOC         17
#define VERSION_LENGTH      21

typedef struct {
    LARGE_INTEGER ConnectionId;
    WDFWORKITEM   Work;
} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, GetContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE EvtPrepareHardware;
EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT EvtSelfManagedIoInit;
EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP EvtSelfManagedIoCleanup;
EVT_WDF_WORKITEM EvtProbe;

static NTSTATUS SendControl(WDFIOTARGET Port, const char *Name, ULONG Code, PVOID Input, ULONG Length)
{
    WDF_MEMORY_DESCRIPTOR    Memory;
    WDF_REQUEST_SEND_OPTIONS Options;
    NTSTATUS                 Status;

    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&Memory, Input, Length);
    WDF_REQUEST_SEND_OPTIONS_INIT(&Options, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&Options, WDF_REL_TIMEOUT_IN_SEC(REQUEST_TIMEOUT_S));
    Status = WdfIoTargetSendIoctlSynchronously(Port, NULL, Code, (Length != 0) ? &Memory : NULL, NULL, &Options, NULL);
    if (!NT_SUCCESS(Status)) {
        LogF("  %s: %08x", Name, Status);
    }
    return Status;
}

static NTSTATUS ConfigurePort(WDFIOTARGET Port)
{
    SERIAL_BAUD_RATE    Baud = { BAUD };
    SERIAL_LINE_CONTROL Line = { STOP_BIT_1, NO_PARITY, 8 };
    SERIAL_HANDFLOW     Flow = { SERIAL_CTS_HANDSHAKE, SERIAL_RTS_HANDSHAKE, FLOW_LIMIT, FLOW_LIMIT };
    SERIAL_TIMEOUTS     Timeouts = { 0 };
    ULONG               Purge = SERIAL_PURGE_RXCLEAR | SERIAL_PURGE_TXCLEAR;
    NTSTATUS            Status;

    Timeouts.ReadTotalTimeoutConstant = READ_TOTAL_MS;
    Timeouts.WriteTotalTimeoutConstant = READ_TOTAL_MS;

    Status = SendControl(Port, "set baud", IOCTL_SERIAL_SET_BAUD_RATE, &Baud, sizeof(Baud));
    if (NT_SUCCESS(Status)) {
        Status = SendControl(Port, "set line", IOCTL_SERIAL_SET_LINE_CONTROL, &Line, sizeof(Line));
    }
    if (NT_SUCCESS(Status)) {
        Status = SendControl(Port, "set timeouts", IOCTL_SERIAL_SET_TIMEOUTS, &Timeouts, sizeof(Timeouts));
    }
    if (NT_SUCCESS(Status)) {
        Status = SendControl(Port, "set handflow", IOCTL_SERIAL_SET_HANDFLOW, &Flow, sizeof(Flow));
    }
    if (NT_SUCCESS(Status)) {
        Status = SendControl(Port, "purge", IOCTL_SERIAL_PURGE, &Purge, sizeof(Purge));
    }
    return Status;
}

static NTSTATUS ReadExactly(WDFIOTARGET Port, UCHAR *Buffer, ULONG Length)
{
    WDF_MEMORY_DESCRIPTOR    Memory;
    WDF_REQUEST_SEND_OPTIONS Options;
    ULONG_PTR                Got = 0;
    NTSTATUS                 Status;

    if (Length == 0) {
        return STATUS_SUCCESS;
    }
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&Memory, Buffer, Length);
    WDF_REQUEST_SEND_OPTIONS_INIT(&Options, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&Options, WDF_REL_TIMEOUT_IN_SEC(REQUEST_TIMEOUT_S));
    Status = WdfIoTargetSendReadSynchronously(Port, NULL, &Memory, NULL, &Options, &Got);
    if (NT_SUCCESS(Status) && Got == Length) {
        return STATUS_SUCCESS;
    }
    LogF("  read: %08x, %Iu of %lu bytes", Status, Got, Length);
    return NT_SUCCESS(Status) ? STATUS_IO_TIMEOUT : Status;
}

static void LogBytes(const char *Label, const UCHAR *Data, ULONG Length)
{
    char  Text[3 * 32 + 1] = "";
    ULONG I;

    for (I = 0; I < Length && I < 32; I++) {
        (void)RtlStringCbPrintfA(Text + 3 * I, sizeof(Text) - 3 * I, " %02x", Data[I]);
    }
    LogF("  %s (%lu):%s", Label, Length, Text);
}

// Send one command and read one event.  Event must hold EVENT_MAX bytes.
static NTSTATUS Command(WDFIOTARGET Port, UCHAR *Packet, ULONG PacketLength, UCHAR *Event, ULONG *EventLength)
{
    WDF_MEMORY_DESCRIPTOR    Memory;
    WDF_REQUEST_SEND_OPTIONS Options;
    ULONG_PTR                Sent = 0;
    NTSTATUS                 Status;

    *EventLength = 0;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&Memory, Packet, PacketLength);
    WDF_REQUEST_SEND_OPTIONS_INIT(&Options, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&Options, WDF_REL_TIMEOUT_IN_SEC(REQUEST_TIMEOUT_S));
    Status = WdfIoTargetSendWriteSynchronously(Port, NULL, &Memory, NULL, &Options, &Sent);
    LogBytes("sent", Packet, PacketLength);
    if (!NT_SUCCESS(Status) || Sent != PacketLength) {
        LogF("  write: %08x, %Iu of %lu bytes", Status, Sent, PacketLength);
        return NT_SUCCESS(Status) ? STATUS_IO_TIMEOUT : Status;
    }

    Status = ReadExactly(Port, Event, EVENT_HEADER);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    LogBytes("header", Event, EVENT_HEADER);
    if (Event[0] != HCI_EVENT) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    Status = ReadExactly(Port, Event + EVENT_HEADER, Event[2]);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    *EventLength = EVENT_HEADER + Event[2];
    LogBytes("answer", Event, *EventLength);

    if (Event[1] != HCI_COMMAND_COMPLETE || *EventLength < EVENT_OPCODE + 2 ||
        Event[EVENT_OPCODE] != Packet[1] || Event[EVENT_OPCODE + 1] != Packet[2]) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return STATUS_SUCCESS;
}

static ULONG Little16(const UCHAR *Data)
{
    return Data[0] | ((ULONG)Data[1] << 8);
}

static void TalkToChip(WDFIOTARGET Port)
{
    UCHAR    Reset[] = { HCI_COMMAND, 0x03, 0x0C, 0x00 };
    UCHAR    Version[] = { HCI_COMMAND, 0x00, 0xFC, 0x01, 0x19 };
    UCHAR    Event[EVENT_MAX];
    ULONG    Length;
    NTSTATUS Status;

    Status = Command(Port, Reset, sizeof(Reset), Event, &Length);
    if (!NT_SUCCESS(Status)) {
        LogF("RESULT no answer to HCI Reset (%08x)", Status);
        return;
    }
    LogF("RESULT chip ALIVE from Windows");

    Status = Command(Port, Version, sizeof(Version), Event, &Length);
    if (!NT_SUCCESS(Status) || Length < VERSION_LENGTH) {
        LogF("version request: %08x, %lu bytes", Status, Length);
        return;
    }
    LogF("version: product %08lx patch %04lx rom %04lx soc %08lx",
         Little16(Event + VERSION_PRODUCT) | (Little16(Event + VERSION_PRODUCT + 2) << 16),
         Little16(Event + VERSION_PATCH), Little16(Event + VERSION_ROM),
         Little16(Event + VERSION_SOC) | (Little16(Event + VERSION_SOC + 2) << 16));
}

VOID EvtProbe(WDFWORKITEM WorkItem)
{
    WDFDEVICE                 Device = WdfWorkItemGetParentObject(WorkItem);
    PDEVICE_CONTEXT           C = GetContext(Device);
    WDF_IO_TARGET_OPEN_PARAMS Open;
    WDFIOTARGET               Port = NULL;
    NTSTATUS                  Status;
    DECLARE_UNICODE_STRING_SIZE(Path, RESOURCE_HUB_PATH_SIZE);

    LogF("probe: connection %08lx%08lx", (ULONG)C->ConnectionId.HighPart, C->ConnectionId.LowPart);
    Status = RESOURCE_HUB_CREATE_PATH_FROM_ID(&Path, C->ConnectionId.LowPart, C->ConnectionId.HighPart);
    if (NT_SUCCESS(Status)) {
        Status = WdfIoTargetCreate(Device, WDF_NO_OBJECT_ATTRIBUTES, &Port);
    }
    if (!NT_SUCCESS(Status)) {
        LogF("RESULT cannot prepare the connection (%08x)", Status);
        return;
    }
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&Open, &Path, GENERIC_READ | GENERIC_WRITE);
    Status = WdfIoTargetOpen(Port, &Open);
    if (!NT_SUCCESS(Status)) {
        LogF("RESULT cannot open the serial port (%08x)", Status);
    } else {
        Status = ConfigurePort(Port);
        if (NT_SUCCESS(Status)) {
            TalkToChip(Port);
        } else {
            LogF("RESULT the serial port refused its settings (%08x)", Status);
        }
        WdfIoTargetClose(Port);
    }
    WdfObjectDelete(Port);
}

NTSTATUS EvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Translated)
{
    PDEVICE_CONTEXT C = GetContext(Device);
    ULONG           I;

    UNREFERENCED_PARAMETER(Raw);
    for (I = 0; I < WdfCmResourceListGetCount(Translated); I++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Entry = WdfCmResourceListGetDescriptor(Translated, I);

        if (Entry->Type == CmResourceTypeConnection &&
            Entry->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_SERIAL &&
            Entry->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_SERIAL_UART) {
            C->ConnectionId.LowPart = Entry->u.Connection.IdLowPart;
            C->ConnectionId.HighPart = (LONG)Entry->u.Connection.IdHighPart;
            return STATUS_SUCCESS;
        }
    }
    LogF("no serial connection in the ACPI resources");
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}

NTSTATUS EvtSelfManagedIoInit(WDFDEVICE Device)
{
    WdfWorkItemEnqueue(GetContext(Device)->Work);
    return STATUS_SUCCESS;
}

VOID EvtSelfManagedIoCleanup(WDFDEVICE Device)
{
    WdfWorkItemFlush(GetContext(Device)->Work);
}

NTSTATUS EvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS Power;
    WDF_OBJECT_ATTRIBUTES        Attributes;
    WDF_WORKITEM_CONFIG          Work;
    WDFDEVICE                    Device;
    NTSTATUS                     Status;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Power);
    Power.EvtDevicePrepareHardware = EvtPrepareHardware;
    Power.EvtDeviceSelfManagedIoInit = EvtSelfManagedIoInit;
    Power.EvtDeviceSelfManagedIoCleanup = EvtSelfManagedIoCleanup;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &Power);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, DEVICE_CONTEXT);
    Status = WdfDeviceCreate(&Init, &Attributes, &Device);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    WDF_WORKITEM_CONFIG_INIT(&Work, EvtProbe);
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Device;
    return WdfWorkItemCreate(&Work, &Attributes, &GetContext(Device)->Work);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    WDF_DRIVER_CONFIG_INIT(&Config, EvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
