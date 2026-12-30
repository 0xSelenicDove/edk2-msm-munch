/* hardware - see hardware.h */
#include "hardware.h"
#include "log.h"

static constexpr UCHAR  kChipAddress = 0x28;
static constexpr DWORD  kVenDelayMs = 10;
static constexpr ULONG  kPinIo = 0x4;           // pin state register in a pin's page
static constexpr ULONG  kPinIn = 1UL << 0;
static constexpr ULONG  kPinOut = 1UL << 1;
static constexpr SIZE_T kEngineLength = 0x1000; // highest register used is below this
static constexpr SIZE_T kPinLength = 0x8;
static constexpr ULONG  kSleepFromUs = 2000;    // shorter waits spin: a sleep would take far longer

static ULONG ReadReg(_In_ const NFC_HARDWARE *Hardware, NFC_REGION Region, ULONG Offset)
{
    return WDF_READ_REGISTER_ULONG(Hardware->Device, reinterpret_cast<PULONG>(Hardware->Base[Region] + Offset));
}

static void WriteReg(_In_ const NFC_HARDWARE *Hardware, NFC_REGION Region, ULONG Offset, ULONG Value)
{
    WDF_WRITE_REGISTER_ULONG(Hardware->Device, reinterpret_cast<PULONG>(Hardware->Base[Region] + Offset), Value);
}

static uint32_t EngineRead(void *Context, uint32_t Offset)
{
    return ReadReg(static_cast<NFC_HARDWARE *>(Context), RegionEngine, Offset);
}

static void EngineWrite(void *Context, uint32_t Offset, uint32_t Value)
{
    WriteReg(static_cast<NFC_HARDWARE *>(Context), RegionEngine, Offset, Value);
}

static uint64_t NowUs(void *)
{
    LARGE_INTEGER Count;
    LARGE_INTEGER Frequency;

    QueryPerformanceCounter(&Count);
    QueryPerformanceFrequency(&Frequency);
    return static_cast<uint64_t>(Count.QuadPart / Frequency.QuadPart) * 1000000 +
           static_cast<uint64_t>(Count.QuadPart % Frequency.QuadPart) * 1000000 / Frequency.QuadPart;
}

static void PauseUs(void *Context, uint32_t Us)
{
    if (Us >= kSleepFromUs) {
        Sleep((Us + 999) / 1000);
        return;
    }
    const uint64_t End = NowUs(Context) + Us;
    while (NowUs(Context) < End) {
        YieldProcessor();
    }
}

NTSTATUS HardwareMap(_Inout_ NFC_HARDWARE *Hardware, _In_ WDFDEVICE Device, _In_ WDFCMRESLIST Resources)
{
    const ULONG Count = WdfCmResourceListGetCount(Resources);
    ULONG       Found = 0;

    Hardware->Device = Device;
    for (ULONG Index = 0; (Index < Count) && (Found < RegionCount); Index++) {
        const CM_PARTIAL_RESOURCE_DESCRIPTOR *Resource = WdfCmResourceListGetDescriptor(Resources, Index);
        if ((Resource == nullptr) || (Resource->Type != CmResourceTypeMemory)) {
            continue;
        }
        if (Resource->u.Memory.Length < ((Found == RegionEngine) ? kEngineLength : kPinLength)) {
            LogF("memory resource %lu is too short: 0x%lx", Found, Resource->u.Memory.Length);
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
        PVOID          Base = nullptr;
        const NTSTATUS Status = WdfDeviceMapIoSpace(Device, Resource->u.Memory.Start, Resource->u.Memory.Length,
                                                    MmNonCached, &Base);
        if (!NT_SUCCESS(Status)) {
            LogF("mapping memory resource %lu failed: 0x%08lx", Found, Status);
            return Status;
        }
        Hardware->Base[Found] = static_cast<PUCHAR>(Base);
        Hardware->Length[Found] = Resource->u.Memory.Length;
        Found++;
    }
    if (Found != RegionCount) {
        LogF("only %lu memory resources", Found);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    return STATUS_SUCCESS;
}

void HardwareUnmap(_Inout_ NFC_HARDWARE *Hardware)
{
    for (ULONG Region = 0; Region < RegionCount; Region++) {
        if (Hardware->Base[Region] != nullptr) {
            WdfDeviceUnmapIoSpace(Hardware->Device, Hardware->Base[Region], Hardware->Length[Region]);
            Hardware->Base[Region] = nullptr;
        }
    }
}

I2C_RESULT HardwarePowerOn(_Inout_ NFC_HARDWARE *Hardware)
{
    const I2C_OPS Ops = { Hardware, EngineRead, EngineWrite, NowUs, PauseUs };

    // The firmware has made both pins outputs.  Download mode low, or the chip would wait for a firmware update.
    WriteReg(Hardware, RegionDownload, kPinIo, 0);
    WriteReg(Hardware, RegionVen, kPinIo, 0);
    Sleep(kVenDelayMs);
    WriteReg(Hardware, RegionVen, kPinIo, kPinOut);
    Sleep(kVenDelayMs);
    return I2cInit(&Hardware->Bus, &Ops, kChipAddress);
}

void HardwarePowerOff(_Inout_ NFC_HARDWARE *Hardware)
{
    WriteReg(Hardware, RegionVen, kPinIo, 0);
}

bool HardwareHasPacket(_In_ const NFC_HARDWARE *Hardware)
{
    return (ReadReg(Hardware, RegionIrq, kPinIo) & kPinIn) != 0;
}
