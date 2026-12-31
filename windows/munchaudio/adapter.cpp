/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * adapter - the Windows sound device "munch built-in audio": start, stop and power.  wave.cpp, topology.cpp and
 * headsettopology.cpp describe it to Windows, playback.c, recording.c and headset.c do the work.
 */
#include "miniports.h"

extern "C" {
#include "guard.h"
#include "sound.h"
#include "../munchuart/filelog.h"
DRIVER_INITIALIZE DriverEntry;
}

#define MAX_SUBDEVICES  8U

static PDRIVER_UNLOAD mPortUnload;

void *__cdecl operator new(size_t Size)
{
    return ExAllocatePool2(POOL_FLAG_NON_PAGED, Size, MUNCH_AUDIO_TAG);
}

// stdunk.lib brings the one without a size.
void __cdecl operator delete(void *Object, size_t Size) noexcept
{
    UNREFERENCED_PARAMETER(Size);
    if (Object != NULL) {
        ExFreePoolWithTag(Object, MUNCH_AUDIO_TAG);
    }
}

/* --- power --- */

class CPower : public IAdapterPowerManagement, public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    CPower() : CUnknown(NULL) {}
    IMP_IAdapterPowerManagement;
};

STDMETHODIMP CPower::NonDelegatingQueryInterface(REFIID Interface, PVOID *Object)
{
    if (!IsEqualGUIDAligned(Interface, IID_IUnknown) &&
        !IsEqualGUIDAligned(Interface, IID_IAdapterPowerManagement)) {
        *Object = NULL;
        return STATUS_INVALID_PARAMETER;
    }
    *Object = static_cast<PADAPTERPOWERMANAGEMENT>(this);
    AddRef();
    return STATUS_SUCCESS;
}

// The audio processor loses everything in hibernation, so it is stopped before and started again afterwards.
STDMETHODIMP_(void) CPower::PowerChangeState(POWER_STATE NewState)
{
    LogF("power: device state D%d", NewState.DeviceState - PowerDeviceD0);
    SoundPower(NewState.DeviceState == PowerDeviceD0);
}

STDMETHODIMP_(NTSTATUS) CPower::QueryPowerChangeState(POWER_STATE NewStateQuery)
{
    UNREFERENCED_PARAMETER(NewStateQuery);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CPower::QueryDeviceCapabilities(PDEVICE_CAPABILITIES PowerDeviceCaps)
{
    UNREFERENCED_PARAMETER(PowerDeviceCaps);
    return STATUS_SUCCESS;
}

static NTSTATUS RegisterPower(PDEVICE_OBJECT Device)
{
    CPower  *Power = new CPower();
    NTSTATUS Status;

    if (Power == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Power->AddRef();
    Status = PcRegisterAdapterPowerManagement(static_cast<PADAPTERPOWERMANAGEMENT>(Power), Device);
    Power->Release();
    return Status;
}

/* --- start --- */

// Port: with one reference if this works, NULL otherwise.
static NTSTATUS AddSubdevice(PDEVICE_OBJECT Device, PIRP Irp, PRESOURCELIST Resources, PCWSTR Name, REFCLSID PortClass,
                             PUNKNOWN Miniport, PPORT *Port)
{
    PPORT    New = NULL;
    NTSTATUS Status;

    *Port = NULL;
    if (Miniport == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Status = PcNewPort(&New, PortClass);
    if (NT_SUCCESS(Status)) {
        Status = New->Init(Device, Irp, Miniport, NULL, Resources);
        if (NT_SUCCESS(Status)) {
            Status = PcRegisterSubdevice(Device, const_cast<PWSTR>(Name), New);
        }
        if (NT_SUCCESS(Status)) {
            *Port = New;
        } else {
            New->Release();
        }
    }
    Miniport->Release();
    return Status;
}

// One of the four.  The names are those in munchaudio.inf.
static NTSTATUS AddEnd(PDEVICE_OBJECT Device, PIRP Irp, PRESOURCELIST Resources, SOUND_END End)
{
    static const struct {
        PCWSTR Wave;
        PCWSTR Topology;
        ULONG  TopologyPin;
    } Ends[] = {
        { L"Wave", L"Topology", TOPOLOGY_PIN_WAVE },
        { L"MicWave", L"MicTopology", MIC_TOPOLOGY_PIN_WAVE },
        { L"HeadsetWave", L"HeadsetTopology", HEADSET_PIN_WAVE },
        { L"HeadsetMicWave", L"HeadsetMicTopology", HEADSET_PIN_WAVE }
    };
    const bool Capture = End == SoundMicrophone || End == SoundHeadsetMicrophone;
    const bool Headset = End == SoundHeadsetSpeaker || End == SoundHeadsetMicrophone;
    PPORT      Wave;
    PPORT      Topology;
    NTSTATUS   Status;

    Status = AddSubdevice(Device, Irp, Resources, Ends[End].Wave, CLSID_PortWaveRT, NewWaveMiniport(End), &Wave);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    Status = AddSubdevice(Device, Irp, Resources, Ends[End].Topology, CLSID_PortTopology,
                          Headset ? NewHeadsetTopologyMiniport(Capture) : NewTopologyMiniport(Capture), &Topology);
    if (NT_SUCCESS(Status)) {
        Status = Capture ? PcRegisterPhysicalConnection(Device, Topology, Ends[End].TopologyPin, Wave, WAVE_PIN_BRIDGE)
                         : PcRegisterPhysicalConnection(Device, Wave, WAVE_PIN_BRIDGE, Topology, Ends[End].TopologyPin);
        Topology->Release();
    }
    Wave->Release();
    return Status;
}

static NTSTATUS StartDevice(PDEVICE_OBJECT Device, PIRP Irp, PRESOURCELIST Resources)
{
    static const SOUND_END All[] = {
        SoundSpeakers, SoundMicrophone, SoundHeadsetSpeaker, SoundHeadsetMicrophone
    };
    NTSTATUS Status = SoundOpen(Device->DriverObject);
    ULONG    I;

    if (NT_SUCCESS(Status)) {
        Status = RegisterPower(Device);
    }
    for (I = 0; I < ARRAYSIZE(All) && NT_SUCCESS(Status); I++) {
        Status = AddEnd(Device, Irp, Resources, All[I]);
    }
    if (!NT_SUCCESS(Status)) {
        SoundClose();
    }
    LogF("result: sound device %s, status 0x%08x", NT_SUCCESS(Status) ? "STARTED" : "not started", Status);
    return Status;
}

/* --- driver --- */

extern "C" {
static DRIVER_ADD_DEVICE AddDevice;
static DRIVER_DISPATCH   PnpDispatch;
static DRIVER_UNLOAD     Unload;
}

_Use_decl_annotations_
static NTSTATUS AddDevice(PDRIVER_OBJECT Driver, PDEVICE_OBJECT PhysicalDevice)
{
    return PcAddAdapterDevice(Driver, PhysicalDevice, StartDevice, MAX_SUBDEVICES, 0);
}

_Use_decl_annotations_
static NTSTATUS PnpDispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    UCHAR Minor = IoGetCurrentIrpStackLocation(Irp)->MinorFunction;

    if (Minor == IRP_MN_STOP_DEVICE || Minor == IRP_MN_SURPRISE_REMOVAL || Minor == IRP_MN_REMOVE_DEVICE) {
        SoundClose();
    }
    return PcDispatchIrp(Device, Irp);
}

_Use_decl_annotations_
static VOID Unload(PDRIVER_OBJECT Driver)
{
    if (mPortUnload != NULL) {
        mPortUnload(Driver);
    }
    GuardFree();
}

_Use_decl_annotations_
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status = GuardInit(RegistryPath);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    Status = PcInitializeAdapterDriver(Driver, RegistryPath, AddDevice);
    if (!NT_SUCCESS(Status)) {
        GuardFree();
        return Status;
    }
    Driver->MajorFunction[IRP_MJ_PNP] = PnpDispatch;
    mPortUnload = Driver->DriverUnload;
    Driver->DriverUnload = Unload;
    return STATUS_SUCCESS;
}
