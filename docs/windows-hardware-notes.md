# Windows hardware notes

**English** | [简体中文](windows-hardware-notes.zh-CN.md)

[Hardware status](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/Hardware-Status)

## How USB host was made to work

The mouse worked right after flashing and stopped after a reboot. Windows logged *port reset failed*. The bootloader initialises the USB 2.0 PHY only in fastboot mode. On a normal boot it leaves the controller powered, with most clocks running, in device mode with `mock_utmi_clk` off. Qualcomm's `UsbConfigDxe` waits for a protocol that this port never provides.

On every boot, `MunchUsbDxe` runs the Linux Synopsys-femto PHY initialisation with the tuning values from the munch device tree. It enables the UTMI clock, selects UTMI as the PIPE clock, stops the device controller and switches the core to host mode. The clock selection follows Linux's `dwc3_qcom_select_utmi_clk`. The port is USB 2.0, so it needs no USB 3.0 PHY. To see the driver status messages, use a build with `MUNCH_QUIET_BOOT` disabled.

The DSDT exposes `USB0` as a standard ACPI xHCI controller (`PNP0D10`). Qualcomm's `qcxhcifilter` (`QCOM25A6`) hung Windows with `CLOCK_WATCHDOG_TIMEOUT`. USB-C works only in host mode. The Windows Type-C port manager and URS role switch both need Qualcomm's PEP, and `QCOM2519` fails to start with `CM_PROB_FAILED_ADD` without the full SM8250 clock and power tables.

The port still uses a placeholder PEP. The closed-source `PmicDxe` from another Qualcomm product hits an assertion and bootloops on munch. `MunchButtonsDxe` reads the buttons directly. See the [USB and touchscreen investigation](touch-usb-investigation.md).

## USB-C power and charging

`MunchOtgDxe` enables the PM8150B OTG boost. In Windows, `battery.asl` turns the boost on for a USB device and off for a charger or an empty port. A hub that gets power after it is connected to the phone will not charge it. Power the hub before connecting it, or reconnect it after powering it.

Windows reads the I2C fuel gauge through standard ACPI battery and charger methods. The reading can be a few percentage points below Android’s smoothed value. Charger interrupts update the Windows charging icon. The 67 W fast-charge mode requires Xiaomi’s charge-pump software.

## Touchscreen (`munchfts`)

Without a working PEP, Windows cannot use Qualcomm's SPI or GPIO drivers on this phone. `MunchTouchDxe` does the hardware setup before Windows starts. It turns on the QUP clocks and muxes GPIO 8–11 for SPI. The `s_ahb` branch can look off because the hardware gates that clock.

The PM8150L touch rails, `ldoc1` at 1.8 V and `ldoc10` at 3.2 V, are controlled by RPMh. SPMI cannot switch them. The firmware sends the RPMh vote through APPS RSC DRV2 using addresses from the AOP command DB. It releases reset on GPIO 33, sets up the GENI serial engine for SPI mode 0 with full-duplex opcode 3, and waits 1 s. Normally it logs only failures. Set `MUNCH_TOUCH_VERBOSE` in `MunchTouchDxe.c` for the full log.

In ACPI, `touch_fts.asl` defines `MFTS0001` and exposes the SE4 registers and GPIO 39 page. After editing an `.asl` file, run *Build munch DSDT.aml* and commit the resulting `DSDT.aml`.

The KMDF driver in `windows/munchfts` reads SE4 directly. It polls the FTS touch frame every 8 ms and sends up to 10 contacts through the Virtual HID Framework. Raw coordinates are in eighths of a pixel (0..8639 × 0..19199). The driver has no interrupt or sleep/resume handling, and the chip misses a narrow strip along the top edge.

The *Build munchfts* workflow builds for ARM64 with the WDK from NuGet and test-signs the package. It produces `munchfts.sys`, `munchfts.inf`, `munchfts.cat` and the self-signed `munchfts-test.cer`.

1. Enable test signing with the [BCD configuration](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/Installation#bcd-configuration).
2. Import `munchfts-test.cer` into *Trusted Root* and *Trusted Publishers*.
3. Run `pnputil /add-driver munchfts.inf /install` from an elevated prompt, then restart. The INF adds `vhf` as a lower filter.

The driver log is at `C:\Windows\Temp\munchfts.log`.

<a id="wifi"></a>
## Wi-Fi (QCA6390)

Wi-Fi reconnected after a long sleep in testing. Sustained use still needs testing.

Before Windows starts, `MunchPcieDxe` powers the QCA6390 through RPMh and brings up PCIe root complex 0. The hypervisor rejects a plain SMMU bypass, so the chip uses a context bank without address translation. Most of the phone's RAM sits above 4 GB. With a 32-bit context bank, the Windows driver stopped with code 10. The working setup uses 64-bit addresses. The SMMU leaves all of the phone's RAM accessible to the Wi-Fi chip. The Android setup on this phone restricts that access. Firmware writes `\munch-pcie.log` to the ESP.

ACPI describes the root complex in `pcie.asl` and `Mcfg.dsl`. Windows sees the chip as `PCI\VEN_17CB&DEV_1101`.

### Install the Qualcomm driver

1. In [WOA-Project/Qualcomm-Reference-Drivers](https://github.com/WOA-Project/Qualcomm-Reference-Drivers), open `8180_CLS/200.0.70.0` and get `qcwlan6800sc8180.cab` (version **1.0.1700**).
2. Extract it into an empty folder with `expand qcwlan6800sc8180.cab -F:* C:\wlan`.
3. Open an elevated prompt and run `pnputil /add-driver C:\wlan\qcwlan6800sc8180.inf /install`.

Versions 1.0.2000, 1.0.2140 and 1.0.2160 crashed Windows before the memory fix. Those versions still need retesting.

### Use the phone's MAC address (optional)

The driver generates a new generic MAC address at each boot. That can prevent the phone from joining networks that only accept registered devices.

1. From rooted Android, run `su -c 'xxd -p /data/vendor/mac_addr/wlan.mac'` to read the phone's 12 hex digits.
2. In Windows Device Manager, open the Qualcomm Wi-Fi adapter and go to **Details → Driver key**. The value ends in a number such as `\0001`.
3. In `regedit`, open the matching key under `HKLM\SYSTEM\CurrentControlSet\Control\Class`. Add a string named `MacAddress` with the value written as `xx:xx:xx:xx:xx:xx`, then restart. Delete the value to undo the change.

The driver's **Network Address** setting (`NetworkAddress`) accepts only locally administered addresses. It silently ignores the phone's factory address. Keep the MAC address private because it identifies the phone.

### Use the phone's radio settings (optional)

The driver normally uses generic board data. If it finds `bdwlan.eff`, it loads that file first and the signed driver package stays intact.

1. From rooted Android, copy `/vendor/firmware_mnt/image/qca6390/bd_l11r.elf`. This is the file Android used on the test phone. Other variants may use a different file.
2. In Windows, save it as `C:\Windows\System32\drivers\bdwlan.eff` and restart. Delete the file to undo the change.

The driver log confirmed the file loaded. Link speed stayed the same in one test. Range has yet to be compared. Keep the file private. It belongs to Qualcomm/Xiaomi and is not included in the repository.

See the [PCIe/Wi-Fi investigation](pcie-wifi-experiment.md) for the bring-up logs and earlier tests.
