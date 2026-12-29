// Bluetooth side of the QCA6390 (HCI over a UART: QUP wrapper 0, serial engine 6).
//
// There is no PEP on this platform, so Qualcomm's UART driver (ACPI\QCOM2518) cannot be used.  The
// firmware (MunchBtDxe) has already enabled the clocks, muxed GPIO 16-19 to the engine, powered the
// chip's rails and raised BT_EN.  munchuart.sys drives the serial engine and offers the port to
// the Bluetooth device below through the resource hub.  It has an ID of its own so that
// Qualcomm's driver never binds to it.
//
//   0x00998000  QUP0 SE6 (GENI) registers
//   0x0011772C  GCC: SE6 clock branch and clock generator (the driver changes the baud rate)
//   639         SE6 interrupt (GIC SPI 607)
Device (UR06)
{
    Name (_HID, "MUAR0001")
    Name (_UID, 6)
    Name (_CCA, Zero)
    // Keep the device in D0: the clocks are not managed by Windows.
    Name (_S0W, Zero)

    Name (_CRS, ResourceTemplate ()
    {
        Memory32Fixed (ReadWrite, 0x00998000, 0x00004000)
        Memory32Fixed (ReadWrite, 0x0011772C, 0x0000001C)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, , , ) { 639 }
    })

    Method (_STA, 0, NotSerialized)
    {
        Return (0x0F)
    }
}

// The chip.  Qualcomm's Bluetooth driver looks for exactly this _HID and _SUB; the driver on the phone
// is patched for the QCA6390.  BT_EN is not listed: the firmware raises it and it stays high.
Device (BTH0)
{
    Name (_HID, "QCOM2571")
    Name (_SUB, "MTP08250")
    Name (_UID, Zero)
    Name (_DEP, Package () { \_SB.UR06 })
    Name (_S0W, Zero)

    Name (_CRS, ResourceTemplate ()
    {
        // 115200 8N1 with RTS/CTS
        UARTSerialBus (115200, DataBitsEight, StopBitsOne, 0xC0, LittleEndian, ParityTypeNone,
            FlowControlHardware, 0x0020, 0x0020, "\\_SB.UR06", 0x00, ResourceConsumer, , )
    })

    Method (_STA, 0, NotSerialized)
    {
        Return (0x0F)
    }
}
