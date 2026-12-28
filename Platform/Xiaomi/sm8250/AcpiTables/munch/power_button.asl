// Power button, without Qualcomm's PMIC drivers.
//
// The key is wired to the PM8150 power-on block (SPMI slave 0, peripheral 0x08, interrupt 0).
// The usual ACPI0011 button device needs the PMIC GPIO controller (PM01) and therefore Qualcomm's
// SPMI/PMIC drivers, which are not installed here.  Instead Windows' inbox Generic Event Device
// takes the PMIC arbiter interrupt, and _EVT clears it and notifies a standard power button.
//
// The charger (PM8150B, SPMI slave 2) shares that interrupt line, so its three interrupts are handled
// here as well.  They tell Windows to read the battery and charger state again (battery.asl).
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
    // The same for the charger's battery side (0x10) and USB input (0x13).  Ones = no interrupt.
    Name (CAPD, Ones)
    Name (UAPD, Ones)
    // And for the USB-C port (0x15).
    Name (TAPD, Ones)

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

    // Read one byte.  Arg0 = channel, Arg1 = register.  Returns Ones on failure.
    Method (SPRD, 2, Serialized)
    {
        Local0 = 0x0E600000 + (Arg0 << 7)
        WR32 (Local0, 0x08000000 | (Arg1 << 4))
        If (SPWT (Local0) == Zero)
        {
            Return (Ones)
        }
        Return (RD32 (Local0 + 0x18) & 0xFF)
    }

    // Write one byte.  Arg0 = channel, Arg1 = register, Arg2 = value.
    Method (SPWR, 3, Serialized)
    {
        Local0 = 0x0C600000 + (Arg0 << 16)
        WR32 (Local0 + 0x10, Arg2)
        WR32 (Local0, Arg1 << 4)
        Return (SPWT (Local0))
    }

    // Change some bits.  Arg0 = channel, Arg1 = register, Arg2 = mask, Arg3 = new bits.
    Method (SPBT, 4, Serialized)
    {
        Local0 = SPRD (Arg0, Arg1)
        If (Local0 == Ones)
        {
            Return (Zero)
        }
        Return (SPWR (Arg0, Arg1, (Local0 & (0xFF ^ Arg2)) | Arg3))
    }

    // Mask a whole block, then prepare one edge interrupt and drop anything left over.
    // Arg0 = channel, Arg1 = interrupt bit, Arg2 = also on the falling edge.
    Method (IRQP, 3, Serialized)
    {
        If (SPWR (Arg0, 0x16, 0xFF) == Zero)       { Return (Zero) }  // EN_CLR
        If (SPBT (Arg0, 0x11, Arg1, Arg1) == Zero) { Return (Zero) }  // SET_TYPE: edge
        If (SPBT (Arg0, 0x12, Arg1, Arg1) == Zero) { Return (Zero) }  // POLARITY_HIGH: rising
        Local0 = Zero
        If (Arg2) { Local0 = Arg1 }
        If (SPBT (Arg0, 0x13, Arg1, Local0) == Zero) { Return (Zero) } // POLARITY_LOW: falling
        SPWR (Arg0, 0x14, 0xFF)                                       // LATCHED_CLR
        WR32 (0x0C600108 + (Arg0 << 16), 0xFF)                        // arbiter IRQ_CLEAR
        Return (One)
    }

    // Let a prepared interrupt through.  Arg0 = channel, Arg1 = interrupt bit.
    Method (IRQE, 2, Serialized)
    {
        WR32 (0x0C600100 + (Arg0 << 16), One)                         // arbiter ACC_ENABLE
        SPWR (Arg0, 0x15, Arg1)                                       // EN_SET
    }

    // Read and clear the pending interrupts of a channel.
    Method (IRQA, 1, Serialized)
    {
        If (Arg0 == Ones)
        {
            Return (Zero)
        }
        Local0 = 0x0C600000 + (Arg0 << 16)
        Local1 = RD32 (Local0 + 0x0104) & 0xFF                        // arbiter IRQ_STATUS
        If (Local1)
        {
            WR32 (Local0 + 0x0108, Local1)                            // arbiter IRQ_CLEAR
            SPWR (Arg0, 0x14, Local1)                                 // LATCHED_CLR
        }
        Return (Local1)
    }

    Method (_INI, 0, Serialized)
    {
        // This code only knows arbiter v5.
        If ((RD32 (0x0C440000) >> 28) != 0x05)
        {
            Return
        }

        // Find our channels.  Also silence every other channel we own: they share this interrupt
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
                    Local4 = Local2 & 0x010FFF00
                    If (Local4 == 0x01000800)     { PAPD = Local1 }
                    ElseIf (Local4 == 0x01021000) { CAPD = Local1 }
                    ElseIf (Local4 == 0x01021300) { UAPD = Local1 }
                    ElseIf (Local4 == 0x01021500) { TAPD = Local1 }
                }
            }
            Local1++
        }

        // Power key: press only.  USB input: cable in and out.  Charger: any change of its state.
        // USB-C port: something attached or detached.
        If (PAPD != Ones)
        {
            If (IRQP (PAPD, 0x01, Zero) == Zero) { PAPD = Ones }
        }
        If (UAPD != Ones)
        {
            If (IRQP (UAPD, 0x10, One) == Zero)  { UAPD = Ones }
        }
        If (CAPD != Ones)
        {
            If (IRQP (CAPD, 0x02, Zero) == Zero) { CAPD = Ones }
        }
        If (TAPD != Ones)
        {
            If (IRQP (TAPD, 0x20, One) == Zero)  { TAPD = Ones }
        }

        // Open the path from the PMIC outwards.
        WR32 (0x0B220114, 0x04)                        // PDC pin 1: level, active high
        WR32 (0x0B220010, RD32 (0x0B220010) | 0x02)    // PDC pin 1: enable
        If (PAPD != Ones) { IRQE (PAPD, 0x01) }
        If (UAPD != Ones) { IRQE (UAPD, 0x10) }
        If (CAPD != Ones) { IRQE (CAPD, 0x02) }
        If (TAPD != Ones) { IRQE (TAPD, 0x20) }
    }

    Method (_EVT, 1, Serialized)
    {
        If (Arg0 != 0x0201)
        {
            Return
        }

        If (IRQA (PAPD) & One)
        {
            Notify (\_SB.PWRB, 0x80)
        }

        Local0 = IRQA (UAPD)
        Local1 = IRQA (CAPD)
        Local2 = IRQA (TAPD)
        If (Local0 | Local2)
        {
            \_SB.ADP1.OTGC ()
            \_SB.BAT0.PLUG = One
        }
        If (Local0 | Local1 | Local2)
        {
            Notify (\_SB.ADP1, 0x80)
            Notify (\_SB.BAT0, 0x80)
        }
    }
}
