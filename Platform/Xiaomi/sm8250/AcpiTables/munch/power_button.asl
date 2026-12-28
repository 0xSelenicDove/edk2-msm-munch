// Power button, without Qualcomm's PMIC drivers.
//
// The key is wired to the PM8150 power-on block (SPMI slave 0, peripheral 0x08, interrupt 0).
// The usual ACPI0011 button device needs the PMIC GPIO controller (PM01) and therefore Qualcomm's
// SPMI/PMIC drivers, which are not installed here.  Instead Windows' inbox Generic Event Device
// takes the PMIC arbiter interrupt, and _EVT clears it and notifies a standard power button.
//
//   PMIC arbiter interrupt -> PDC pin 1 -> SPI 481 -> GSIV 0x201 (level, active high)
//
// Register layout: PMIC arbiter v5, as in Linux spmi-pmic-arb.c and qcom-pdc.c.

Device (PWRB)
{
    Name (_HID, EisaId ("PNP0C0C"))
    Name (_UID, Zero)
}

Device (GED0)
{
    Name (_HID, "ACPI0013")
    Name (_UID, Zero)
    Name (_CRS, ResourceTemplate ()
    {
        Interrupt (ResourceConsumer, Level, ActiveHigh, ExclusiveAndWake, ,, ) { 0x00000201 }
    })

    // Arbiter channel (APID) of the power-on block.  Ones = not found, button disabled.
    Name (PAPD, Ones)

    Method (RD32, 1, Serialized)
    {
        OperationRegion (RREG, SystemMemory, Arg0, 0x04)
        Field (RREG, DWordAcc, NoLock, Preserve) { RVAL, 32 }
        Return (RVAL)
    }

    Method (WR32, 2, Serialized)
    {
        OperationRegion (WREG, SystemMemory, Arg0, 0x04)
        Field (WREG, DWordAcc, NoLock, Preserve) { WVAL, 32 }
        WVAL = Arg1
    }

    // Wait for an SPMI transfer.  Arg0 = channel address.  Returns One on success.
    Method (SPWT, 1, Serialized)
    {
        Local0 = 100
        While (Local0 > Zero)
        {
            Local1 = RD32 (Arg0 + 0x08)
            If (Local1 & One)
            {
                If (Local1 & 0x0E) { Return (Zero) }
                Return (One)
            }
            Stall (10)
            Local0--
        }
        Return (Zero)
    }

    // Write one byte of the power-on block.  Arg0 = register, Arg1 = value.
    Method (SPWR, 2, Serialized)
    {
        Local0 = 0x0C600000 + (PAPD << 16)
        WR32 (Local0 + 0x10, Arg1)
        WR32 (Local0, Arg0 << 4)
        Return (SPWT (Local0))
    }

    // Change bit 0 of a power-on block register.  Arg0 = register, Arg1 = new bit.
    Method (SPB0, 2, Serialized)
    {
        Local0 = 0x0E600000 + (PAPD << 7)
        WR32 (Local0, 0x08000000 | (Arg0 << 4))
        If (SPWT (Local0) == Zero)
        {
            Return (Zero)
        }
        Return (SPWR (Arg0, (RD32 (Local0 + 0x18) & 0xFE) | Arg1))
    }

    Method (_INI, 0, Serialized)
    {
        // This code only knows arbiter v5.
        If ((RD32 (0x0C440000) >> 28) != 0x05)
        {
            Return
        }

        // Find our channel.  Also silence every other channel we own: they share this interrupt
        // line, and nothing in Windows would ever clear them.  Channels owned by other
        // processors are left alone.
        Local0 = RD32 (0x0C440004) & 0x07FF
        If (Local0 > 0x0200)
        {
            Local0 = 0x0200
        }
        Local1 = Zero
        While (Local1 < Local0)
        {
            Local2 = RD32 (0x0C440900 + (Local1 << 2))
            If (Local2 != Zero)
            {
                If ((RD32 (0x0C40A700 + (Local1 << 2)) & 0x07) == Zero)
                {
                    Local3 = 0x0C600100 + (Local1 << 16)
                    If (RD32 (Local3) & One)
                    {
                        WR32 (Local3, Zero)
                    }
                    // Bits 8-19: slave and peripheral.  Bit 24: this channel gets the interrupts.
                    If ((Local2 & 0x010FFF00) == 0x01000800)
                    {
                        PAPD = Local1
                    }
                }
            }
            Local1++
        }
        If (PAPD == Ones)
        {
            Return
        }

        // Mask the whole block, then make the key interrupt fire on press only.
        If (SPWR (0x16, 0xFF) == Zero)     { Return }  // EN_CLR
        If (SPB0 (0x11, One) == Zero)      { Return }  // SET_TYPE: edge
        If (SPB0 (0x12, One) == Zero)      { Return }  // POLARITY_HIGH: press
        If (SPB0 (0x13, Zero) == Zero)     { Return }  // POLARITY_LOW: not release

        // Drop anything left from the boot menu, then open the path from the PMIC outwards.
        SPWR (0x14, 0xFF)                              // LATCHED_CLR
        Local4 = 0x0C600000 + (PAPD << 16)
        WR32 (Local4 + 0x0108, 0xFF)                   // arbiter IRQ_CLEAR
        WR32 (0x0B220114, 0x04)                        // PDC pin 1: level, active high
        WR32 (0x0B220010, RD32 (0x0B220010) | 0x02)    // PDC pin 1: enable
        WR32 (Local4 + 0x0100, One)                    // arbiter ACC_ENABLE
        SPWR (0x15, One)                               // EN_SET: power key
    }

    Method (_EVT, 1, Serialized)
    {
        If ((Arg0 != 0x0201) || (PAPD == Ones))
        {
            Return
        }

        Local0 = 0x0C600000 + (PAPD << 16)
        Local1 = RD32 (Local0 + 0x0104) & 0xFF         // arbiter IRQ_STATUS
        WR32 (Local0 + 0x0108, Local1)                 // arbiter IRQ_CLEAR
        SPWR (0x14, Local1)                            // LATCHED_CLR
        If (Local1 & One)
        {
            Notify (\_SB.PWRB, 0x80)
        }
    }
}
