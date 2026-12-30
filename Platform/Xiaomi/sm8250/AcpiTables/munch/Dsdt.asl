//
// NOTE: The 3rd parameter (i.e. ComplianceRevision) must be >=2 for 64-bit integer support.
//
DefinitionBlock("DSDT.AML", "DSDT", 0x02, "QCOMM ", "SDM850 ", 3)
{
    Scope(\_SB_) {

		// Include("addSub.asl")
        Include("dsdt_common.asl")
		// Include("cust_dsdt.asl") 

        // Primary controller through the Windows USB Role Switch framework.
        Include("usb_xhci.asl")

        // PM8150B Type-C/OTG control path used to negotiate host mode and
        // switch on VBUS for the physical connector.
        Include("pmic_typec.asl")

        // FocalTech touch controller (SPI), driven directly by munchfts.sys.
        Include("touch_fts.asl")

        // PCIe root complex 0 with the QCA6390 Wi-Fi/BT chip (brought up by MunchPcieDxe).
        Include("pcie.asl")

		//
        // Buttons
		//
        Include("power_button.asl")

        // Battery level (I2C fuel gauge) and charger state.  Uses the helpers in power_button.asl.
        Include("battery.asl")

        //
        // Bluetooth
        //
        Include("bluetooth.asl")

        // NFC controller (I2C), driven directly by munchnfc.dll.
        Include("nfc.asl")
   }
}
