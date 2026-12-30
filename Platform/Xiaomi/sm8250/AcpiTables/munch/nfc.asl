// NXP SN100 NFC controller (NCI over I2C: QUP wrapper 0, serial engine 1, address 0x28).
//
// There is no PEP on this platform, so Qualcomm's I2C/GPIO stack cannot be used.  The firmware
// (MunchNfcDxe) has already enabled the clocks and muxed GPIO 4/5 to the engine.  munchnfc.dll
// drives the serial engine and the pins directly and polls the interrupt pin.
//
// The driver relies on this order of the memory resources:
//   0x00984000  QUP0 SE1 (GENI) registers
//   0x0F953000  GPIO 83   VEN, chip enable
//   0x0F96E000  GPIO 110  firmware download request, kept low
//   0x0F96F000  GPIO 111  interrupt, high while the chip has data
Device (NFC0)
{
    Name (_HID, "MNFC0001")
    Name (_UID, Zero)
    Name (_CCA, Zero)
    // The clocks are not managed by Windows.
    Name (_S0W, Zero)

    Name (_CRS, ResourceTemplate ()
    {
        Memory32Fixed (ReadWrite, 0x00984000, 0x00004000)
        Memory32Fixed (ReadWrite, 0x0F953000, 0x00001000)
        Memory32Fixed (ReadWrite, 0x0F96E000, 0x00001000)
        Memory32Fixed (ReadWrite, 0x0F96F000, 0x00001000)
    })

    OperationRegion (GCCN, SystemMemory, 0x0011713C, 0x04)
    Field (GCCN, DWordAcc, NoLock, Preserve) { S1CB, 32 }
    OperationRegion (GCCW, SystemMemory, 0x00152008, 0x04)
    Field (GCCW, DWordAcc, NoLock, Preserve) { VOT0, 32 }

    // Touching the engine without its clocks would hang the phone, so hide the device unless
    // the firmware asked for the wrapper and engine clocks (bits 6-9, 11) and the engine's runs.
    Method (_STA, 0, NotSerialized)
    {
        If (((VOT0 & 0x0BC0) != 0x0BC0) || (S1CB & 0x80000000))
        {
            Return (Zero)
        }
        Return (0x0F)
    }
}
