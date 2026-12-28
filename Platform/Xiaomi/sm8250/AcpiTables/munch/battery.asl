// Battery level and charger state, without Qualcomm's drivers.
//
// The fuel gauge (bq27z561, or the compatible nfg1000) sits on its own I2C bus.  Windows' inbox
// battery driver only needs a standard ACPI battery, so the methods below read the gauge directly:
//
//   QUP wrapper 2, serial engine 2 ("SE16", 0x888000), GPIO 48/49, I2C address 0x55
//
// The charger state comes from the PM8150B (SPMI slave 2) through the PMIC arbiter, using the
// register helpers of GED0 (power_button.asl).  GED0 also takes the charger's interrupts and
// notifies both devices below, so Windows sees the cable going in or out at once.
//
// The gauge and the charging settings are only read.  Written are only the
// role of the USB-C port and the switch of the phone's own 5 V output (OTGC), which would
// otherwise hide a charger.
//
// Register layout: Linux gcc-sm8250.c, i2c-qcom-geni.c and Xiaomi's bq27z561_fg_munch.c.

Device (ADP1)
{
    Name (_HID, "ACPI0003")
    Name (_UID, Zero)
    Name (_PCL, Package () { \_SB })

    // Arbiter channels of the charger's battery side, power path and USB input.  Ones = not found.
    Name (CH10, Ones)
    Name (CH11, Ones)
    Name (CH13, Ones)
    // The same for the USB-C port, and the channel that may write to the power path.
    Name (CH15, Ones)
    Name (WR11, Ones)
    // One once the port can detect both chargers and USB devices.
    Name (DUAL, Zero)
    // Last state given to Windows.
    Name (LAST, Zero)

    Method (_INI, 0, Serialized)
    {
        // This code only knows arbiter v5.
        If ((\_SB.GED0.RD32 (0x0C440000) >> 28) != 0x05)
        {
            Return
        }

        // Any owner will do: the observer channels can read every block.
        Local0 = \_SB.GED0.RD32 (0x0C440004) & 0x07FF
        If (Local0 > 0x0200)
        {
            Local0 = 0x0200
        }
        Local1 = Zero
        While (Local1 < Local0)
        {
            Local2 = \_SB.GED0.RD32 (0x0C440900 + (Local1 << 2)) & 0x000FFF00
            If (Local2 == 0x00021000)     { CH10 = Local1 }
            ElseIf (Local2 == 0x00021100) { CH11 = Local1 }
            ElseIf (Local2 == 0x00021300) { CH13 = Local1 }
            ElseIf (Local2 == 0x00021500) { CH15 = Local1 }
            If (Local2 == 0x00021100)
            {
                If ((\_SB.GED0.RD32 (0x0C40A700 + (Local1 << 2)) & 0x07) == Zero) { WR11 = Local1 }
            }
            Local1++
        }

        // TYPE_C_MODE_CFG (0x1544): the bootloader leaves the port as "charger only", which never
        // detects a USB device.  Allow both roles, charger first, as Xiaomi's driver does.
        // Bits 0-2: disabled, sink only, source only.  Bit 4: try sink first.
        If (\_SB.GED0.TAPD != Ones)
        {
            // The firmware's 5 V is already on, which the port takes for a voltage error: it would
            // not detect anything until the next restart.  So start again without it, unless a
            // charger is supplying power.
            If ((USBP () == Zero) && (WR11 != Ones))
            {
                \_SB.GED0.SPBT (WR11, 0x40, One, Zero)
                \_SB.GED0.SPBT (\_SB.GED0.TAPD, 0x44, 0x17, One)
                Sleep (50)
            }
            DUAL = \_SB.GED0.SPBT (\_SB.GED0.TAPD, 0x44, 0x17, 0x10)
        }
        OTGC ()
    }

    // Switch the phone's own 5 V output.  The firmware (MunchOtgDxe) always turns it on, for USB
    // devices.  With it on, the phone feeds its own port and never sees a charger plugged in later.
    // So: on for a USB device, off for a charger or an empty port, unchanged if unsure.
    Method (OTGC, 0, Serialized)
    {
        Local0 = CRD (CH11, 0x40)               // DCDC_CMD_OTG, bit 0: 5 V output on
        If ((WR11 == Ones) || (Local0 == Ones))
        {
            Return
        }
        Local0 &= One
        Local1 = Local0                         // wanted state
        Local2 = CRD (CH15, 0x09)               // state machine, bit 5: attached
        Local3 = CRD (CH15, 0x0B)               // misc status, bit 6: phone is the power source
        If (USBP ())
        {
            Local1 = Zero
        }
        ElseIf ((Local2 != Ones) && (Local3 != Ones))
        {
            If (Local2 & 0x20)
            {
                // Source status (0x1508), bits 2-4: a device that wants power.
                Local1 = ((Local3 & 0x40) && (CRD (CH15, 0x08) & 0x1C))
            }
            ElseIf (DUAL)
            {
                Local1 = Zero
            }
        }
        If (Local1) { Local1 = One }
        If (Local1 != Local0)
        {
            \_SB.GED0.SPBT (WR11, 0x40, One, Local1)
        }
    }

    // One if the phone runs from its USB input.
    Method (USBP, 0, Serialized)
    {
        // POWER_PATH_STATUS (0x110B), bit 4: USB input in use, bit 0: input valid.
        Local0 = CRD (CH11, 0x0B)
        Return ((Local0 != Ones) && ((Local0 & 0x11) == 0x11))
    }

    // Read a charger register.  Arg0 = channel, Arg1 = register.  Returns Ones if unknown.
    Method (CRD, 2, Serialized)
    {
        If (Arg0 == Ones)
        {
            Return (Ones)
        }
        Return (\_SB.GED0.SPRD (Arg0, Arg1))
    }

    // One if there is surely no cable power.  This follows the cable faster than anything else.
    Method (NOVB, 0, Serialized)
    {
        // USB input interrupt levels (0x1310), bit 4: plugged in.
        Return ((CRD (CH13, 0x10) & 0x10) == Zero)
    }

    // One if a charger is connected, Zero if not or unknown.  The cable power counts, not the
    // power path: the charger needs a moment to start, and nothing would tell Windows afterwards.
    Method (ACIN, 0, Serialized)
    {
        Local0 = CRD (CH13, 0x10)               // as in NOVB
        If ((Local0 == Ones) || ((Local0 & 0x10) == Zero))
        {
            Return (Zero)
        }
        If (USBP ())
        {
            Return (One)
        }
        // DCDC_CMD_OTG (0x1140), bit 0: the phone itself supplies the 5 V, for a USB device.
        Local0 = CRD (CH11, 0x40)
        If ((Local0 == Ones) || (Local0 & One))
        {
            Return (Zero)
        }
        Return (One)
    }

    // One if the charger says it is charging the battery.
    Method (CHGG, 0, Serialized)
    {
        // BATTERY_CHARGER_STATUS_1 (0x1006), bits 0-2: 1 trickle, 2 pre, 3 full on, 4 taper.
        Local0 = CRD (CH10, 0x06)
        If (Local0 == Ones)
        {
            Return (Zero)
        }
        Local0 &= 0x07
        Return ((Local0 >= One) && (Local0 <= 0x04))
    }

    Method (_PSR, 0, Serialized)
    {
        LAST = ACIN ()
        Return (LAST)
    }
}

Device (BAT0)
{
    Name (_HID, EisaId ("PNP0C0A"))
    Name (_UID, Zero)
    Name (_PCL, Package () { \_SB })

    // One once the gauge has answered.
    Name (RDY, Zero)

    // Returned by GRED when the gauge does not answer (registers are 16 bits wide).
    Name (GERR, 0x00010000)

    // Clocks: wrapper 2 status bits, engine clock source, and the vote register.
    OperationRegion (GCCQ, SystemMemory, 0x0011E000, 0x0400)
    Field (GCCQ, DWordAcc, NoLock, Preserve)
    {
        Offset (0x004), MAHB, 32,               // bit 31 = off
        Offset (0x008), SAHB, 32,               // bit 1 = hardware gating
        Offset (0x26C), S2CB, 32,
        Offset (0x270), S2CM, 32,               // clock source: command
        Offset (0x274), S2CF, 32                // clock source: config, 0 = 19.2 MHz crystal
    }
    OperationRegion (GCCV, SystemMemory, 0x00152010, 0x04)
    Field (GCCV, DWordAcc, NoLock, Preserve) { VOTE, 32 }

    // Pins: GPIO 48 (data) and 49 (clock).
    OperationRegion (PN48, SystemMemory, 0x0F530000, 0x04)
    Field (PN48, DWordAcc, NoLock, Preserve) { P48C, 32 }
    OperationRegion (PN49, SystemMemory, 0x0F531000, 0x04)
    Field (PN49, DWordAcc, NoLock, Preserve) { P49C, 32 }

    // GENI serial engine.
    OperationRegion (GENI, SystemMemory, 0x00888000, 0x1000)
    Field (GENI, DWordAcc, NoLock, Preserve)
    {
        Offset (0x020), FDEF, 32,               // FORCE_DEFAULT
        Offset (0x024), OUTC, 32,               // OUTPUT_CTRL
        Offset (0x028), CGCC, 32,               // CGC_CTRL
        Offset (0x048), MCLK, 32,               // SER_M_CLK_CFG
        Offset (0x064), IFDS, 32,               // IF_DISABLE_RO
        Offset (0x068), FWRV, 32,               // FW_REVISION_RO
        Offset (0x07C), CSEL, 32,               // CLK_SEL
        Offset (0x254), BGRN, 32,               // BYTE_GRANULARITY
        Offset (0x258), DMAE, 32,               // DMA_MODE_EN
        Offset (0x260), TPK0, 32,               // TX_PACKING_CFG0/1
        Offset (0x264), TPK1, 32,
        Offset (0x26C), TXLN, 32,               // I2C_TX_TRANS_LEN
        Offset (0x270), RXLN, 32,               // I2C_RX_TRANS_LEN
        Offset (0x278), SCLC, 32,               // I2C_SCL_COUNTERS
        Offset (0x284), RPK0, 32,               // RX_PACKING_CFG0/1
        Offset (0x288), RPK1, 32,
        Offset (0x600), MCMD, 32,               // M_CMD0
        Offset (0x604), MCTL, 32,               // M_CMD_CTRL
        Offset (0x610), MSTA, 32,               // M_IRQ_STATUS
        Offset (0x614), MIEN, 32,               // M_IRQ_EN
        Offset (0x618), MCLR, 32,               // M_IRQ_CLEAR
        Offset (0x700), TXFF, 32,               // TX_FIFO
        Offset (0x780), RXFF, 32,               // RX_FIFO
        Offset (0x804), RXST, 32,               // RX_FIFO_STATUS
        Offset (0xE18), GSIE, 32,               // GSI_EVENT_EN
        Offset (0xE1C), SIEN, 32,               // SE_IRQ_EN
        Offset (0xE30), DGEN, 32                // DMA_GENERAL_CFG
    }

    // Turn the bus clocks on.  Returns One when all of them run: touching the engine without
    // its clocks would hang the phone.
    Method (CLKS, 0, Serialized)
    {
        VOTE = VOTE | 0x4F                      // core, s_ahb, m_ahb, core_2x, SE2
        SAHB = SAHB & 0xFFFFFFFD                // no hardware gating, or the status is useless
        Local0 = 200
        While ((MAHB | SAHB | S2CB) & 0x80000000)
        {
            If (Local0 == Zero) { Return (Zero) }
            Stall (50)
            Local0--
        }

        If (S2CF != Zero)
        {
            S2CF = Zero
            S2CM = S2CM | One
            Local0 = 200
            While (S2CM & One)
            {
                If (Local0 == Zero) { Return (Zero) }
                Stall (50)
                Local0--
            }
        }
        Return (One)
    }

    // Set the engine up as an I2C master, 100 kHz, polled FIFO.  Returns One on success.
    Method (BUSI, 0, Serialized)
    {
        If (CLKS () == Zero)
        {
            Return (Zero)
        }
        // The bootloader must have loaded the I2C firmware (protocol 3) and left the FIFO usable.
        If ((((FWRV >> 8) & 0xFF) != 0x03) || (IFDS & One))
        {
            Return (Zero)
        }

        P48C = 0x04                             // function 1, no pull, 2 mA
        P49C = 0x04

        GSIE = Zero
        MCLR = 0xFFFFFFFF
        CGCC = CGCC | 0x7F
        DGEN = DGEN | 0x0F
        OUTC = 0x7F
        FDEF = One
        SIEN = SIEN | 0x0F
        MIEN = MIEN | 0x7F
        DMAE = DMAE & 0xFFFFFFFE

        // Four bytes per FIFO word, most significant bit first.
        TPK0 = 0x0007F8FE
        TPK1 = 0x000FFEFE
        RPK0 = 0x0007F8FE
        RPK1 = 0x000FFEFE
        BGRN = Zero

        CSEL = Zero
        MCLK = 0x71                             // 19.2 MHz / 7, enabled
        SCLC = 0x00A02C1A                       // high 10, low 11, cycle 26
        Return (One)
    }

    // Wait for an I2C command.  Returns One on success.
    Method (I2CW, 0, Serialized)
    {
        Local0 = 400                            // 20 ms
        While (Local0 > Zero)
        {
            Local1 = MSTA
            // Overrun, illegal, failure, no answer, bus error, arbitration lost.
            If (Local1 & 0x340E) { Return (Zero) }
            If (Local1 & One) { Return (One) }
            Stall (50)
            Local0--
        }
        MCTL = 0x02                             // abort
        Sleep (2)
        Return (Zero)
    }

    // Read one 16-bit gauge register once.  Returns GERR on failure.
    Method (GRD1, 1, Serialized)
    {
        MCLR = 0xFFFFFFFF
        TXLN = One
        MCMD = 0x0800AA04                       // write to 0x55, no stop
        TXFF = Arg0
        If (I2CW () == Zero) { Return (GERR) }

        MCLR = 0xFFFFFFFF
        RXLN = 0x02
        MCMD = 0x1000AA00                       // read from 0x55
        If (I2CW () == Zero) { Return (GERR) }
        If ((RXST & 0x01FFFFFF) == Zero) { Return (GERR) }
        Return (RXFF & 0xFFFF)
    }

    // The same with retries.
    Method (GRED, 1, Serialized)
    {
        Local0 = 3
        While (Local0 > Zero)
        {
            Local1 = GRD1 (Arg0)
            If (Local1 != GERR) { Return (Local1) }
            Sleep (1)
            Local0--
        }
        Return (GERR)
    }

    // mAh to mWh at the nominal 3.87 V.
    Method (MWH, 1, NotSerialized)
    {
        Return ((Arg0 * 387) / 100)
    }

    Name (BIXP, Package ()
    {
        Zero,                                   //  0 revision
        Zero,                                   //  1 unit: mW, mWh
        17415,                                  //  2 design capacity: 4500 mAh
        17415,                                  //  3 last full charge
        One,                                    //  4 rechargeable
        3870,                                   //  5 design voltage
        870,                                    //  6 warning
        522,                                    //  7 low: 3 %
        One,                                    //  8 cycle count
        95000,                                  //  9 accuracy
        0xFFFFFFFF, 0xFFFFFFFF,                 // 10 sampling times
        0xFFFFFFFF, 0xFFFFFFFF,                 // 12 averaging intervals
        4, 4,                                   // 14 granularity
        "munch",                                // 16 model
        "1",                                    // 17 serial number
        "LiPo",                                 // 18 type
        "Xiaomi"                                // 19 maker
    })

    // Set by GED0 when the cable went in or out.
    Name (PLUG, Zero)

    // Last voltage read, in mV.
    Name (BVLT, Zero)

    Name (BSTP, Package () { Zero, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF })

    Method (_INI, 0, Serialized)
    {
        If (BUSI () == Zero) { Return }

        // Windows wants the full capacity to stay the same while discharging: read it once.
        Local0 = GRED (0x12)
        If ((Local0 == GERR) || (Local0 == Zero)) { Return }
        BIXP [3] = MWH (Local0)
        Local1 = GRED (0x2A)
        If ((Local1 != GERR) && (Local1 != Zero))
        {
            BIXP [8] = Local1
        }
        RDY = One
    }

    Method (_STA, 0, NotSerialized)
    {
        // Bit 4: battery present.
        If (RDY) { Return (0x1F) }
        Return (0x0F)
    }

    Method (_BIX, 0, Serialized)
    {
        Return (BIXP)
    }

    Method (_BST, 0, Serialized)
    {
        // "Unknown" until everything has been read.  Never a made-up level: Windows shuts down
        // on an empty battery.
        BSTP [0] = Zero
        BSTP [1] = 0xFFFFFFFF
        BSTP [2] = 0xFFFFFFFF
        BSTP [3] = 0xFFFFFFFF
        If (RDY == Zero) { Return (BSTP) }

        // In case an interrupt was missed.
        \_SB.ADP1.OTGC ()

        // Give a charger that was just connected up to 3 seconds to start.
        If (PLUG)
        {
            PLUG = Zero
            Local0 = 30
            While ((Local0 > Zero) && \_SB.ADP1.ACIN () && !\_SB.ADP1.CHGG ())
            {
                Sleep (100)
                Local0--
            }
        }

        BVLT = GRED (0x08)                      // mV
        Local1 = GRED (0x0C)                    // mA, signed, positive = charging
        Local2 = GRED (0x10)                    // mAh left
        If ((BVLT == GERR) || (Local1 == GERR) || (Local2 == GERR))
        {
            Return (BSTP)
        }

        Local3 = One                            // charging
        If (Local1 & 0x8000)
        {
            Local1 = 0x00010000 - Local1
            Local3 = Zero
        }

        // Tell Windows if the charger came or went since it last asked.
        Local4 = \_SB.ADP1.ACIN ()
        If (Local4 != \_SB.ADP1.LAST)
        {
            \_SB.ADP1.LAST = Local4
            Notify (\_SB.ADP1, 0x80)
        }

        // The charger knows first: the gauge's current lags behind the cable.
        Local5 = One                            // discharging
        If (\_SB.ADP1.NOVB () == Zero)
        {
            If (Local4 && \_SB.ADP1.CHGG ())
            {
                Local5 = 0x02                   // charging
            }
            ElseIf (Local4 && (Local1 < 50))
            {
                Local5 = Zero                   // plugged in and full
            }
            ElseIf (Local3 && (Local1 >= 50))
            {
                Local5 = 0x02
            }
        }

        // mW, or unknown while the measured current still has the old direction.
        Local0 = (Local1 * BVLT) / 1000
        If (Local1 >= 50)
        {
            If ((Local5 == 0x02) != (Local3 == One))
            {
                Local0 = 0xFFFFFFFF
            }
        }

        // The full capacity was read at boot, so the level may drift just past it.
        Local6 = MWH (Local2)
        Local7 = DerefOf (BIXP [3])
        If (Local6 > Local7) { Local6 = Local7 }

        BSTP [0] = Local5
        BSTP [1] = Local0
        BSTP [2] = Local6
        BSTP [3] = BVLT
        Return (BSTP)
    }

    Method (_DSM, 4, Serialized)
    {
        If ((Arg0 == ToUUID ("4c2067e3-887d-475c-9720-4af1d3ed602e")) && (Arg1 == Zero))
        {
            Switch (ToInteger (Arg2))
            {
                // Functions 0 and 3 exist.
                Case (0) { Return (Buffer () { 0x09 }) }
                // While charging, poll _BST at least every 30 seconds.
                Case (3) { Return (Package () { 30 }) }
            }
        }
        Return (Buffer () { 0x00 })
    }
}
