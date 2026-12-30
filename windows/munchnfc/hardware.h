/* hardware - registers and pins of the NFC controller, mapped into the driver's process */
#pragma once

#include <windows.h>
#include <wdf.h>
#include "genii2c.h"

// Order of the memory resources in nfc.asl.
enum NFC_REGION { RegionEngine = 0, RegionVen, RegionDownload, RegionIrq, RegionCount };

struct NFC_HARDWARE {
    WDFDEVICE Device;
    PUCHAR    Base[RegionCount];
    SIZE_T    Length[RegionCount];
    I2C_BUS   Bus;
};

NTSTATUS HardwareMap(_Inout_ NFC_HARDWARE *Hardware, _In_ WDFDEVICE Device, _In_ WDFCMRESLIST Resources);
void     HardwareUnmap(_Inout_ NFC_HARDWARE *Hardware);

// Restart the chip and set up the bus.
I2C_RESULT HardwarePowerOn(_Inout_ NFC_HARDWARE *Hardware);
void       HardwarePowerOff(_Inout_ NFC_HARDWARE *Hardware);

// TRUE while the chip has a packet for us.
bool HardwareHasPacket(_In_ const NFC_HARDWARE *Hardware);
