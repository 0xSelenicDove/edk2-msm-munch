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

The KMDF driver in `windows/munchfts` reads SE4 directly. It polls the FTS touch frame every 8 ms and sends up to 10 contacts through the Virtual HID Framework. Raw coordinates are in eighths of a pixel (0..8639 × 0..19199). Touch works after sleep, although the driver has no interrupt or dedicated sleep/resume handling. The chip misses a narrow strip along the top edge.

The *Build munchfts* workflow builds for ARM64 with the WDK from NuGet and test-signs the package. It produces `munchfts.sys`, `munchfts.inf`, `munchfts.cat` and the self-signed `munchfts-test.cer`.

1. Enable test signing with the [BCD configuration](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/Installation#bcd-configuration).
2. Download [`munchfts-arm64.zip`](https://github.com/0xSelenicDove/edk2-msm-munch/releases/latest/download/munchfts-arm64.zip) from the latest release and extract it.
3. Import `munchfts-test.cer` into *Trusted Root* and *Trusted Publishers*.
4. In the extracted folder, run `pnputil /add-driver munchfts.inf /install` from an elevated prompt, then restart. The INF adds `vhf` as a lower filter.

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

## Bluetooth (QCA6390)

Bluetooth works in Windows on the test phone (2026-12-29): pairing, headset audio while streaming music from the internet, a mouse, and signing in with a passkey from another device. It also comes back after a restart and after sleep. Two headsets can be connected at once; the sound outputs disappear for a few seconds while the second one connects.

Headset microphones do not work. For Bluetooth on a UART, Windows requires that call audio bypasses the Bluetooth driver and goes straight to the audio hardware. Qualcomm's driver sends it over SLIMbus to the audio processor, which has no working Windows driver on this phone. Music is not affected.

The repository has only part of what Windows needs. The rest belongs to Qualcomm and cannot be published here, so there is no ready-made package. A script builds it on your own computer from files that you supply.

| Part | Where it comes from |
| :--- | :--- |
| Power, clocks and pins | Firmware: `MunchBtDxe` |
| Serial port driver | `windows/munchuart` in this repository |
| Bluetooth driver `qcbtfmuart8250.sys`, patched for the QCA6390 | Not included. `windows/munchbt` patches the original |
| Chip firmware: a patch file and a settings file (NVM) | Not included. Android has them on its Bluetooth partition as `htbtfw20.tlv` and `htnv20.bin` |

Without the missing parts, Windows shows an unknown device for the chip. This does no harm.

The Bluetooth side of the chip is connected to a UART: serial engine 6 of QUP wrapper 0, GPIO 16–19. Qualcomm's own UART driver needs a working PEP. On every boot, `MunchBtDxe` starts the clocks, tests the serial engine, powers the chip and raises `BT_EN` on GPIO 21. It then sends an HCI Reset and a version request, and writes the result to `\munch-bt.log` on the ESP. If the chip answers, it stays on for Windows.

`munchuart` is a KMDF driver for Windows' serial framework (SerCx2). It binds to `ACPI\MUAR0001` from `bluetooth.asl`. The chip starts at 115200 baud and Qualcomm's driver then switches to 3 Mbaud. The port driver cannot make 3.2 Mbaud, which is the default in Qualcomm's INF. It writes the baud rates, the amount of data, and any overruns (lost data) and line errors to `C:\Windows\Temp\munchuart.log`. The *Build munchuart and munchbtprobe* workflow builds and test-signs it. `munchbtprobe` is a test client that sends the same two commands from inside Windows. It binds only to `ACPI\MUBT0001`, so to use it, change `_HID` of `BTH0` in `bluetooth.asl` and rebuild `DSDT.aml`.

The places to patch in the driver and the settings came from the [elish project](https://github.com/dtpmilke/elish), which got the same chip working on a Xiaomi Pad 5 Pro.

### Build and install the Bluetooth driver

You need firmware v1.1.0 or later, [test signing](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/Installation#bcd-configuration), a rooted Android and a computer with Python 3.9 or later.

1. Get Qualcomm's original driver, [`qcbtfmuart8250.sys`](https://github.com/WOA-Project/windows_silicon_qcom_kona/blob/22221a09e02cb7054792427af60299b1c34d3c3e/Drivers/Bluetooth/BTFMUART/qcbtfmuart8250.sys). The script accepts only this version. Save it in `windows/munchbt` in your copy of this repository; Git ignores Qualcomm's files there.
2. From rooted Android, copy `/vendor/bt_firmware/image/htbtfw20.tlv` and `/vendor/bt_firmware/image/htnv20.bin` to the same folder.
3. Open a terminal in `windows/munchbt`, install the one requirement and build the package. The script stops if it does not recognise a file.

   ```
   python -m pip install -r requirements.txt
   python build_package.py --driver qcbtfmuart8250.sys --patch htbtfw20.tlv --settings htnv20.bin
   ```

4. Copy the new `package` folder to Windows on the phone, for example to `C:\munchbt`. Download [`munchuart-arm64.zip`](https://github.com/0xSelenicDove/edk2-msm-munch/releases/latest/download/munchuart-arm64.zip) from the latest release and extract its files to `C:\munchuart`.
5. In an elevated Command Prompt, trust the two test certificates and install the drivers, the serial port first:

   ```
   certutil -addstore Root C:\munchuart\munchuart-test.cer
   certutil -addstore TrustedPublisher C:\munchuart\munchuart-test.cer
   pnputil /add-driver C:\munchuart\munchuart.inf /install
   certutil -addstore Root C:\munchbt\munchbt-test.cer
   certutil -addstore TrustedPublisher C:\munchbt\munchbt-test.cer
   pnputil /add-driver C:\munchbt\munchbt.inf /install
   ```

6. Restart Windows.

The script makes a new certificate each time and never saves its private key. The package contains Qualcomm's files, so do not share it. To undo the installation, find the two `oem*.inf` names with `pnputil /enum-drivers`, remove each with `pnputil /delete-driver oemNN.inf /uninstall`, and restart. Then remove the certificates with `certutil -delstore Root "munchbt test"` and `certutil -delstore TrustedPublisher "munchbt test"`, and the same for `"munchuart test"`.

## Sleep on battery

On battery, the phone can turn itself off after about 45 minutes of sleep. Sleep here is light standby and uses about 7.5% of the battery per hour. Windows allows 5%, then hibernates. This does not happen on the charger.

With pre-release `20261230-6e3bc7d` or later and crash dumps turned off, your open work comes back when you turn the phone on ([how to turn them off](hibernation-investigation.md#resuming-works)). This was tested with `shutdown /h`, not yet with Windows hibernating by itself. With older firmware, your open work is lost.

To keep the phone in sleep instead, run these commands in an elevated Command Prompt:

```
powercfg /setdcvalueindex scheme_current sub_presence standbybudgetpercent 100
powercfg /setdcvalueindex scheme_current sub_presence standbyreservetime 0
powercfg /setactive scheme_current
```

With these settings the test phone stayed on (2026-12-29). It keeps using battery while it sleeps, and Windows can still hibernate when the battery is almost empty. To undo the change, set the values to 5 and 1200 and run the last command again.
