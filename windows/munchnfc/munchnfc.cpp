/*
 * munchnfc - NFC driver for Xiaomi munch (POCO F4): NXP SN100 on QUP wrapper 0, serial engine 1.
 *
 * Windows' NFC class extension (NfcCx) speaks NCI and serves the applications.  This UMDF 2 client
 * carries its packets to and from the chip.  Received packets are found by polling the interrupt pin,
 * because this platform has no GPIO driver.
 *
 * The chip keeps the radio settings that Android stored in it; the driver sends no vendor commands.
 */
#include <windows.h>
#include <wdf.h>
#include <NfcCx.h>

#include "hardware.h"
#include "log.h"

static constexpr LONGLONG  kFastPollUs = 1000;      // while packets are flowing
static constexpr LONGLONG  kSlowPollUs = 10000;
static constexpr ULONGLONG kFastPollForMs = 200;
static constexpr DWORD     kReadErrorDelayMs = 20;
static constexpr ULONG     kMaxLoggedReadErrors = 20;
static constexpr ULONG     kMaxStalePackets = 4;

struct DEVICE_CONTEXT {
    NFC_HARDWARE Hardware;
    SRWLOCK      BusLock;                   // zero is SRWLOCK_INIT
    WDFMEMORY    Received;                  // describes Packet
    HANDLE       Stop;                      // manual reset
    HANDLE       Kick;                      // auto reset: something was sent, so an answer is near
    HANDLE       Timer;
    HANDLE       Thread;
    UCHAR        Packet[NCI_MAX_PACKET];
};
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, GetContext)

extern "C" DRIVER_INITIALIZE      DriverEntry;
static EVT_WDF_DRIVER_UNLOAD             OnUnload;
static EVT_WDF_DRIVER_DEVICE_ADD         OnDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE   OnPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE   OnReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY           OnD0Entry;
static EVT_WDF_DEVICE_D0_EXIT            OnD0Exit;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP    OnDeviceCleanup;
static EVT_NFC_CX_WRITE_NCI_PACKET       OnWritePacket;

// ------------------------------------------------------------------------- receiving

/* Fetch a packet if there is one and pass it on.  Returns true if the chip had something to say. */
static bool ReceivePacket(_Inout_ DEVICE_CONTEXT *Context, _Inout_ ULONG *Errors)
{
    I2C_RESULT Result = I2C_OK;
    size_t     Length = 0;
    bool       Pending;

    AcquireSRWLockExclusive(&Context->BusLock);
    Pending = HardwareHasPacket(&Context->Hardware);
    if (Pending) {
        Result = NciReadPacket(&Context->Hardware.Bus, Context->Packet, &Length);
    }
    ReleaseSRWLockExclusive(&Context->BusLock);

    if (!Pending) {
        return false;
    }
    if (Result != I2C_OK) {
        if ((*Errors)++ < kMaxLoggedReadErrors) {
            LogF("read failed: %s, irq %08x status %08x", I2cResultText(Result), Context->Hardware.Bus.LastIrq,
                 Context->Hardware.Bus.LastStatus);
        }
        Sleep(kReadErrorDelayMs);
        return true;
    }

    // Without the lock: NfcCx may send its next packet before this call returns.
    LogPacket("rx", Context->Packet, Length);
    NTSTATUS Status = WdfMemoryAssignBuffer(Context->Received, Context->Packet, Length);
    if (NT_SUCCESS(Status)) {
        Status = NfcCxNciReadNotification(Context->Hardware.Device, Context->Received);
    }
    if (!NT_SUCCESS(Status)) {
        LogF("NfcCx did not take the packet: 0x%08lx", Status);
    }
    return true;
}

static DWORD WINAPI ReceiveThread(_In_ LPVOID Parameter)
{
    DEVICE_CONTEXT *Context = static_cast<DEVICE_CONTEXT *>(Parameter);
    const HANDLE    Events[] = { Context->Stop, Context->Kick, Context->Timer };
    ULONGLONG       FastUntil = GetTickCount64() + kFastPollForMs;
    ULONG           Errors = 0;

    while (WaitForSingleObject(Context->Stop, 0) != WAIT_OBJECT_0) {
        if (ReceivePacket(Context, &Errors)) {
            FastUntil = GetTickCount64() + kFastPollForMs;
            continue;
        }

        LARGE_INTEGER Due;
        Due.QuadPart = -10 * ((GetTickCount64() < FastUntil) ? kFastPollUs : kSlowPollUs);
        if (!SetWaitableTimer(Context->Timer, &Due, 0, nullptr, nullptr, FALSE)) {
            LogF("SetWaitableTimer failed: %lu", GetLastError());
            WdfDeviceSetFailed(Context->Hardware.Device, WdfDeviceFailedAttemptRestart);
            break;
        }
        const DWORD Wait = WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, INFINITE);
        if (Wait == WAIT_OBJECT_0 + 1) {
            FastUntil = GetTickCount64() + kFastPollForMs;
        } else if (Wait == WAIT_FAILED) {
            LogF("waiting failed: %lu", GetLastError());
            WdfDeviceSetFailed(Context->Hardware.Device, WdfDeviceFailedAttemptRestart);
            break;
        }
    }
    return 0;
}

/* Anything the chip says before NfcCx has asked would be taken for the answer to its first command. */
static void DiscardEarlyPackets(_Inout_ DEVICE_CONTEXT *Context)
{
    for (ULONG Count = 0; (Count < kMaxStalePackets) && HardwareHasPacket(&Context->Hardware); Count++) {
        size_t           Length = 0;
        const I2C_RESULT Result = NciReadPacket(&Context->Hardware.Bus, Context->Packet, &Length);

        LogF("early packet dropped: %s", I2cResultText(Result));
        LogPacket("rx", Context->Packet, Length);
    }
}

static NTSTATUS StartReceiving(_Inout_ DEVICE_CONTEXT *Context)
{
    ResetEvent(Context->Stop);
    Context->Thread = CreateThread(nullptr, 0, ReceiveThread, Context, 0, nullptr);
    if (Context->Thread == nullptr) {
        LogF("CreateThread failed: %lu", GetLastError());
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

static void StopReceiving(_Inout_ DEVICE_CONTEXT *Context)
{
    if (Context->Thread == nullptr) {
        return;
    }
    SetEvent(Context->Stop);
    WaitForSingleObject(Context->Thread, INFINITE);
    CloseHandle(Context->Thread);
    Context->Thread = nullptr;
}

// ------------------------------------------------------------------------- sending

static void OnWritePacket(_In_ WDFDEVICE Device, _In_ WDFREQUEST Request)
{
    DEVICE_CONTEXT *Context = GetContext(Device);
    PVOID           Buffer = nullptr;
    size_t          Length = 0;

    const NTSTATUS Status = WdfRequestRetrieveInputBuffer(Request, NCI_HEADER_LEN, &Buffer, &Length);
    if (!NT_SUCCESS(Status)) {
        LogF("packet to send is not readable: 0x%08lx", Status);
        WdfRequestComplete(Request, Status);
        return;
    }

    LogPacket("tx", static_cast<const UCHAR *>(Buffer), Length);
    AcquireSRWLockExclusive(&Context->BusLock);
    const I2C_RESULT Result = NciWritePacket(&Context->Hardware.Bus, static_cast<const UCHAR *>(Buffer), Length);
    const ULONG      Irq = Context->Hardware.Bus.LastIrq;
    const ULONG      EngineStatus = Context->Hardware.Bus.LastStatus;
    ReleaseSRWLockExclusive(&Context->BusLock);

    if (Result != I2C_OK) {
        LogF("write failed: %s, irq %08lx status %08lx", I2cResultText(Result), Irq, EngineStatus);
        WdfRequestComplete(Request, STATUS_IO_DEVICE_ERROR);
        return;
    }
    SetEvent(Context->Kick);
    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, Length);
}

// ------------------------------------------------------------------------- power

static NTSTATUS TellNfcCx(_In_ WDFDEVICE Device, NFC_CX_HOST_ACTION Action)
{
    NFC_CX_HARDWARE_EVENT Event = {};

    Event.HostAction = Action;
    Event.HardwareStatus = STATUS_SUCCESS;
    return NfcCxHardwareEvent(Device, &Event);
}

static NTSTATUS OnD0Entry(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE)
{
    DEVICE_CONTEXT  *Context = GetContext(Device);
    const I2C_RESULT Result = HardwarePowerOn(&Context->Hardware);
    NTSTATUS         Status = (Result == I2C_OK) ? STATUS_SUCCESS : STATUS_DEVICE_HARDWARE_ERROR;

    LogF("power on: %s, irq pin %d", I2cResultText(Result), HardwareHasPacket(&Context->Hardware) ? 1 : 0);
    if (NT_SUCCESS(Status)) {
        DiscardEarlyPackets(Context);
        Status = StartReceiving(Context);
    }
    if (NT_SUCCESS(Status)) {
        Status = TellNfcCx(Device, HostActionStart);
        LogF("NfcCx start: 0x%08lx", Status);
    }
    if (!NT_SUCCESS(Status)) {
        // The framework does not call OnD0Exit after a failure here.
        StopReceiving(Context);
        HardwarePowerOff(&Context->Hardware);
    }
    return Status;
}

static NTSTATUS OnD0Exit(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    DEVICE_CONTEXT *Context = GetContext(Device);

    // NfcCx still talks to the chip while it stops, so the receiving thread goes last.
    const NTSTATUS Status = TellNfcCx(Device, HostActionStop);
    StopReceiving(Context);
    HardwarePowerOff(&Context->Hardware);
    LogF("power off (to D-state %d): 0x%08lx", static_cast<int>(TargetState) - WdfPowerDeviceD0, Status);
    return Status;
}

static NTSTATUS OnPrepareHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST, _In_ WDFCMRESLIST Translated)
{
    return HardwareMap(&GetContext(Device)->Hardware, Device, Translated);
}

static NTSTATUS OnReleaseHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST)
{
    HardwareUnmap(&GetContext(Device)->Hardware);
    return STATUS_SUCCESS;
}

// ------------------------------------------------------------------------- set-up

static void CloseIfOpen(_Inout_ HANDLE *Handle)
{
    if (*Handle != nullptr) {
        CloseHandle(*Handle);
        *Handle = nullptr;
    }
}

static void OnDeviceCleanup(_In_ WDFOBJECT Object)
{
    DEVICE_CONTEXT *Context = GetContext(static_cast<WDFDEVICE>(Object));

    CloseIfOpen(&Context->Timer);
    CloseIfOpen(&Context->Kick);
    CloseIfOpen(&Context->Stop);
}

static NTSTATUS CreateDeviceObjects(_In_ WDFDEVICE Device)
{
    DEVICE_CONTEXT       *Context = GetContext(Device);
    WDF_OBJECT_ATTRIBUTES Attributes;

    Context->Stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Context->Kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Context->Timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if ((Context->Stop == nullptr) || (Context->Kick == nullptr) || (Context->Timer == nullptr)) {
        LogF("creating events failed: %lu", GetLastError());
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Device;
    return WdfMemoryCreatePreallocated(&Attributes, Context->Packet, sizeof(Context->Packet), &Context->Received);
}

/*
 * Look for ordinary tags.  The phone does not call other phones and never acts as a card.  NfcCx has no
 * way to stop it answering other phones: a target mode of 0 means all of them, so give the narrowest one.
 */
static NTSTATUS SetDiscovery(_In_ WDFDEVICE Device)
{
    NFC_CX_RF_DISCOVERY_CONFIG Config;

    NFC_CX_RF_DISCOVERY_CONFIG_INIT(&Config);
    Config.PollConfig = NFC_CX_POLL_DEFAULT | NFC_CX_POLL_NFC_15693;
    Config.NfcIPMode = 0;
    Config.NfcIPTgtMode = NFC_CX_NFCIP_TGT_NFC_ACTIVE_A;
    Config.NfcCEMode = 0;
    return NfcCxSetRfDiscoveryConfig(Device, &Config);
}

static NTSTATUS OnDeviceAdd(_In_ WDFDRIVER, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    NFC_CX_CLIENT_CONFIG         Config;
    WDF_PNPPOWER_EVENT_CALLBACKS Callbacks;
    WDF_OBJECT_ATTRIBUTES        Attributes;
    WDFDEVICE                    Device = nullptr;
    NTSTATUS                     Status;

    NFC_CX_CLIENT_CONFIG_INIT(&Config, NFC_CX_TRANSPORT_I2C);
    Config.EvtNfcCxWriteNciPacket = OnWritePacket;
    // Leave the secure element alone, and do not rewrite settings that already have the right value.
    Config.DriverFlags = NFC_CX_DRIVER_DISABLE_NFCEE_DISCOVERY | NFC_CX_DRIVER_DISABLE_HOST_CARD_EMULATION |
                         NFC_CX_DRIVER_ENABLE_EEPROM_WRITE_PROTECTION;
    Status = NfcCxDeviceInitConfig(DeviceInit, &Config);
    if (!NT_SUCCESS(Status)) {
        LogF("NfcCxDeviceInitConfig failed: 0x%08lx", Status);
        return Status;
    }

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Callbacks);
    Callbacks.EvtDevicePrepareHardware = OnPrepareHardware;
    Callbacks.EvtDeviceReleaseHardware = OnReleaseHardware;
    Callbacks.EvtDeviceD0Entry = OnD0Entry;
    Callbacks.EvtDeviceD0Exit = OnD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &Callbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, DEVICE_CONTEXT);
    Attributes.EvtCleanupCallback = OnDeviceCleanup;
    Status = WdfDeviceCreate(&DeviceInit, &Attributes, &Device);
    if (!NT_SUCCESS(Status)) {
        LogF("WdfDeviceCreate failed: 0x%08lx", Status);
        return Status;
    }

    Status = CreateDeviceObjects(Device);
    if (NT_SUCCESS(Status)) {
        Status = NfcCxDeviceInitialize(Device);
    }
    if (NT_SUCCESS(Status)) {
        Status = SetDiscovery(Device);
    }
    LogF("device added: 0x%08lx", Status);
    return Status;
}

static void OnUnload(_In_ WDFDRIVER)
{
    LogF("unloaded");
    LogClose();
}

extern "C" NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    LogOpen();
    LogF("munchnfc 1.0.0 loaded");
    WDF_DRIVER_CONFIG_INIT(&Config, OnDeviceAdd);
    Config.EvtDriverUnload = OnUnload;
    const NTSTATUS Status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(Status)) {
        LogF("WdfDriverCreate failed: 0x%08lx", Status);
        LogClose();
    }
    return Status;
}
