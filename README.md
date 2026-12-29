# EDK2 UEFI Firmware for Xiaomi POCO F4 / Redmi K40S (`munch`)

**English** | [简体中文](README.zh-CN.md)

<div align="center">

![GitHub Workflow Status](https://img.shields.io/github/actions/workflow/status/0xSelenicDove/edk2-msm-munch/build-munch.yml?branch=master&label=Build%20UEFI)
![GitHub Release](https://img.shields.io/github/v/release/0xSelenicDove/edk2-msm-munch?label=Latest%20Release)
![License](https://img.shields.io/badge/License-BSD--2--Clause-blue.svg)

**A high-performance Tianocore EDK2 UEFI environment and dual-boot bootloader for the Xiaomi POCO F4 / Redmi K40S (Codename: `munch`), powered by the Qualcomm Snapdragon 870 (SM8250-AC).**

</div>

---

## 📱 Supported Devices

| Parameter | Specification |
| :--- | :--- |
| **Device Model** | Xiaomi POCO F4 / Redmi K40S |
| **Codename** | `munch` / `munch_in` |
| **SoC** | Qualcomm Snapdragon 870 5G (`SM8250-AC`) |
| **CPU Architecture** | ARM64 (`aarch64` / Cortex-A77 + Cortex-A55) |
| **RAM** | 6GB / 8GB / 12GB LPDDR5 |
| **Display Panel** | 1080 × 2400 AMOLED (60Hz Framebuffer GOP) |
| **Android Firmware** | Xiaomi HyperOS 1.0 / MIUI 13 & 14 (Android 13 / 14 GKI Kernel) |
| **Target OS** | Microsoft Windows 11 ARM64 (Build 22621+), Linux, Android Dual-Boot |

---

## ✨ Features & Enhancements

* **Boots Windows 11 ARM64 to the desktop** with the A/B slot setup below.
* **Boot menu with working buttons:** a small driver (`MunchButtonsDxe`) reads Volume Up/Down and Power straight from the PM8150, because Qualcomm's `PmicDxe`/`ButtonsDxe` do not work on munch.
* **Android ⇄ Windows choice:** Windows starts by default; the UEFI Boot Manager has a *Reboot to other slot* entry that switches to Android.
* **Native File System Drivers:** `NtfsDxe`, `FatPkg` (`EnhancedFatDxe`), `ExfatDxe`, `Ext2Dxe`.
* **Direct Windows ARM Loader:** BDS detects `\EFI\Microsoft\Boot\bootmgfw.efi` on the mounted filesystems.
* **USB host works:** `MunchOtgDxe` powers the port (VBUS) and `MunchUsbDxe` brings the USB controller up in host mode before Windows starts, so a **USB mouse/keyboard works in Windows** through Windows' standard xHCI driver.
* **Touchscreen works:** `MunchTouchDxe` powers the FocalTech controller (RPMh rails, reset, SPI engine) and a small Windows driver, `munchfts` (`windows/munchfts`), reports touches to Windows as a 10-point HID touchscreen. See [Touchscreen](#touchscreen-munchfts).
* **Wi-Fi works:** `MunchPcieDxe` powers the QCA6390, brings up its PCIe link and lets it reach memory, so Qualcomm's Windows driver can run it. See [Wi-Fi](#wifi).
* **Random `CLOCK_WATCHDOG_TIMEOUT` crashes fixed:** Windows was given the memory where the Android kernel of the boot image loads. One page there (`0xA2200000`, the kernel's RTIC table) freezes any CPU core that clears it. That 64 MB area is now reserved, and `sfc /scannow`, which used to crash every time, finishes.
* **Quiet start:** only the logo and the boot menu hint; driver status text is switched off (`MUNCH_QUIET_BOOT`).

---

## 🎮 Boot Menu & Buttons

| Button | Action |
| :--- | :--- |
| **Volume Up** | Tap during the splash ("Press any side button for Boot Options", ~5 s) to open the UEFI front page |
| **Volume Down** | Move the highlight down |
| **Power** | Select |

On the front page choose **Boot Manager**. Useful entries:

* **Windows Boot Manager** – start Windows now.
* **Reboot to other slot** – switch to Android (slot A) and reboot.

If you do nothing, Windows starts after the splash.

> [!NOTE]
> Holding Volume Up during power-on is taken by the phone's own bootloader (recovery). Tap it *after* the splash text appears.

---

## 🚀 Install

> [!WARNING]
> Flashing carries risk, so back up `boot_a` first. UEFI goes only into **slot B** and Android stays in **slot A**, so you can switch back if something goes wrong.

The easiest way is **[woa-installer](https://github.com/0xSelenicDove/woa-installer)**, a Windows/macOS app (or Python CLI) that does the whole dual-boot flow for you over USB. It was tested end to end on munch: it installs Windows, runs the UEFI installer against the other slot and boots it, and Windows reaches the desktop unattended.

**You need:** an unlocked bootloader, Magisk root (grant the `adb shell` user superuser), USB debugging on, a **Windows 11 ARM64 ISO**, and `uefi-installer-munch.zip` from [Releases](https://github.com/0xSelenicDove/edk2-msm-munch/releases) (or point the installer at this repo and it downloads the latest zip).

1. Download `woa-installer-macos.dmg` or `woa-installer-windows.exe` from the [woa-installer releases](https://github.com/0xSelenicDove/woa-installer/releases) (unsigned: macOS right-click > Open; Windows SmartScreen: More info > Run anyway).
2. Connect the phone, run the wizard, pick the ISO and the UEFI zip (or `0xSelenicDove/edk2-msm-munch` as the repo), and follow the steps. If the `esp`/`win` partitions don't exist yet it can create them (this erases user data and asks you to confirm).
3. Let the read-only **pre-check** pass, then install. Stock Android stays untouched in **slot A**; UEFI goes in slot B and the phone reboots into Windows.
4. First boot sets itself up and signs in automatically (user `user`, blank password).
5. Switch OS later with the menu (*Reboot to other slot*), or from a PC with `tools/munch-switch-os.sh windows|android`.

Command line equivalent: `python3 woa_installer.py --iso Win11_ARM64.iso --repo 0xSelenicDove/edk2-msm-munch`.

If the phone gets stuck: hold **Power + Volume Down** for 10–15 seconds to enter fastboot, then run `fastboot set_active a` and `fastboot reboot` to return to Android.

> [!NOTE]
> At the very last shutdown/restart step Windows shows an `INTERNAL_POWER_ERROR` blue screen (known firmware issue). Hold the power button to restart; the install is fine. If the first boot of Windows setup ever fails, reinstall rather than retrying.
>
> A short press of the power button puts Windows to sleep and wakes it again; a USB mouse also wakes it, touch does not. Keep the button set to **Sleep** in Windows, not **Shut down**. This is light standby, not deep sleep, so the battery drains faster than in Android's sleep.

<details>
<summary>Manual install (A/B slot dual boot)</summary>

1. Phone has an unlocked bootloader, Magisk/root, and the Windows 11 ARM64 install on `sda36` (NTFS) + ESP on `sda35`.
2. **Back up** `boot_a` first (`dd if=/dev/block/bootdevice/by-name/boot_a of=/sdcard/boot_a_stock.img`).
3. Download `uefi-installer-munch.zip` from the [latest release](https://github.com/0xSelenicDove/edk2-msm-munch/releases/latest) and push it to the phone. (Builds marked *Pre-release* are the newest code and may be untested.)
4. As root, copy `boot_a` into `boot_b`, then run the installer against slot B:
   ```bash
   dd if=/dev/block/bootdevice/by-name/boot_a of=/dev/block/bootdevice/by-name/boot_b bs=1M
   mkdir -p /data/local/tmp/installer && unzip -o /data/local/tmp/uefi-installer.zip -d /data/local/tmp/installer
   cd /data/local/tmp/installer && chmod -R 755 .
   sed -i 's/^slot=.*/slot=_b/' META-INF/com/google/android/update-binary
   sh META-INF/com/google/android/update-binary dummy 1 /data/local/tmp/uefi-installer.zip
   ```
5. Boot slot B: `fastboot set_active b && fastboot reboot`.

</details>

---

### Optimal BCD Configuration
For fast, clean, and error-free boot:
```cmd
bcdedit /store BCD /set {bootmgr} device boot
bcdedit /store BCD /set {default} device locate=\Windows\system32\winload.efi
bcdedit /store BCD /set {default} osdevice locate=\Windows
bcdedit /store BCD /set {default} path \Windows\system32\winload.efi
bcdedit /store BCD /set {default} systemroot \Windows
bcdedit /store BCD /set {default} testsigning Yes
bcdedit /store BCD /set {default} nointegritychecks Yes
bcdedit /store BCD /set {default} hypervisorlaunchtype Off
bcdedit /store BCD /set {default} vsmlaunchtype Off
bcdedit /store BCD /set {default} quietboot Yes
bcdedit /store BCD /set {default} bootstatuspolicy IgnoreAllFailures
```

---

## 🛠️ Troubleshooting & Knowledge Base

### 1. Error `0xc000000f` Right After Windows Logo
* **Cause:** When duplicate `\Windows\` directories exist on both `sda35` (FAT32 ESP) and `sda36` (NTFS), BCD's `locate` matches Partition 35 first, running out of space and missing subsystem files.
* **Fix:** Keep `sda35` clean with **only `/EFI/`**. Let the embedded `NtfsDxe` driver mount `sda36` directly.

### 2. Error `0xc0e90002` (Code Integrity Failed)
* **Fix:** Ensure `testsigning Yes` and `nointegritychecks Yes` are set in BCD, and offline driver packages in `DriverStore` have valid catalog associations.

### 3. `MEMORY_MANAGEMENT` BSOD / Windows freezes at the spinner
* Use the build from `master` as-is. The memory map here keeps the layout that reaches the desktop.
* Do **not** limit RAM or change the memory map without testing: a 4 GB-limited map and a hand-merged USB/menu build both froze at the spinner during bring-up.
* Keep `0xA0000000`–`0xA3FFFFFF` reserved in `PlatformMemoryMapLib`. It looks like free RAM, but it holds the Android kernel with its RTIC table, and Windows hangs when it clears that page.

---

## 📊 Current Status (Windows 11 ARM on POCO F4)

> [!WARNING]
> **Work in progress.** Windows boots to the desktop, a **USB mouse/keyboard works**, the **touchscreen works** (needs the `munchfts` driver, see below), **Wi-Fi works** (needs Qualcomm's driver, see below), and you can switch between Android and Windows at startup.

| Component | Status | Details |
| :--- | :--- | :--- |
| **UEFI firmware / boot** | 🟢 **Working** | Boots, mounts ESP + NTFS, starts Windows |
| **Boot menu + buttons** | 🟢 **Working** | Volume Up/Down + Power via `MunchButtonsDxe`; Android ⇄ Windows via A/B slots |
| **Display (GOP framebuffer)** | 🟢 **Working** | 1080 × 2400 framebuffer at `0x9c000000` |
| **UFS Storage** | 🟢 **Working** | `ufs.asl` |
| **USB-C host (mouse/keyboard/USB network adapter)** | 🟢 **Working** | Firmware brings the controller up in host mode; Windows uses the inbox xHCI driver (`PNP0D10`). The phone's port is USB 2.0 hardware |
| **USB-C power (VBUS/OTG)** | 🟢 **Working** | `MunchOtgDxe` enables the PM8150B OTG boost. In Windows, `battery.asl` then turns it on for a USB device and off for a charger or an empty port, so both can be plugged in at any time. Known limit: a hub that gets its own power **after** it was connected to the phone does not charge the phone. Power the hub first, then connect it (or reconnect it) |
| **USB-C device mode / role switching** | 🔴 **Not working** | Needs the Type-C manager and a real PEP (see below) |
| **Touchscreen** | 🟢 **Working** | FocalTech FTS on SPI (QUP SE4). Firmware `MunchTouchDxe` + ACPI `MFTS0001` + Windows driver `munchfts` (VHF touchscreen). The outermost ~25 px at the top edge are hard to reach; no sleep/resume support yet |
| **Date and time** | 🟢 **Working** | `MunchClockDxe` sets the clock from the PMIC RTC counter plus an offset kept on the ESP (`\EFI\munch\clock.txt`); `tools/windows/munch-clock-sync.ps1` keeps that offset current from Windows |
| **Wi-Fi** | 🟢 **Working (new)** | QCA6390 on PCIe. Firmware `MunchPcieDxe` + ACPI + Qualcomm's driver 1.0.1700, installed by hand. Tested on one phone: 5 GHz, Wi-Fi 6, WPA2-Enterprise. It works after a short sleep. Long use, long sleep and speed are untested; see [Wi-Fi](#wifi) for the known gaps |
| **Bluetooth** | 🟡 **Research** | Same QCA6390 over UART; the Windows driver depends on the PEP |
| **Battery level / charging in Windows** | 🟢 **Working (new)** | Standard ACPI battery and charger (`battery.asl`) that read the I2C fuel gauge directly; Windows' inbox driver is enough. Tested on one phone. The level is the gauge's own, so it can be a few points below Android's smoothed number. The icon follows the charger through its interrupts. No 67 W fast charging: that needs Xiaomi's charge pump software |
| **Cellular** | 🔴 **Not supported** | External SDX55 modem over PCIe/MHI; Windows' cellular stack expects an integrated modem. Use a USB tether or Ethernet adapter meanwhile |
| **NFC** | 🟠 **Looks possible** | NXP chip on a normal I2C bus, and Windows has the NFC protocol built in, so a small driver of our own may be enough. Not started or tested. See [the investigation](docs/fingerprint-nfc-investigation.md#nfc) |
| **Fingerprint reader** | 🔴 **Not supported** | The FPC or Goodix sensor in the power button appears to be read only by a closed vendor app in the phone's secure world (TrustZone). Our own driver would mean reverse engineering that app, so it is not planned. Use a PIN or password; the power button itself works. See [the investigation](docs/fingerprint-nfc-investigation.md#fingerprint) |
| **GPU / Audio / Sensors / Camera** | ⚪ **Not started** | Need ACPI nodes and drivers that are not present yet |

### How USB host was made to work
* The bootloader leaves the USB controller powered, with most clocks running, but in **device mode** and with `mock_utmi_clk` off. Qualcomm's own USB bring-up driver (`UsbConfigDxe`) never runs on this platform because it waits for a protocol nothing provides.
* The USB 2.0 PHY is only configured by the bootloader in fastboot mode, so `MunchUsbDxe` also runs the Linux Synopsys-femto PHY init (with munch's tuning values from the device tree) on every boot; without it the mouse worked only right after a flash and died after any restart (Windows logged *port reset failed*).
* `MunchUsbDxe` (firmware) enables the UTMI clock, selects UTMI as the PIPE clock (the port is USB 2.0 only, so the USB 3.0 PHY is not needed; same trick as Linux `dwc3_qcom_select_utmi_clk`), stops the device controller and switches the core to host mode. Its status lines are only printed in builds without `MUNCH_QUIET_BOOT`.
* The DSDT exposes `USB0` as a plain ACPI xHCI (`PNP0D10`). Qualcomm's `qcxhcifilter` driver (`QCOM25A6`) hangs Windows with `CLOCK_WATCHDOG_TIMEOUT`, so it is not used.
* Windows' own USB-C stack is not used either: the Type-C port manager and URS role switch depend on Qualcomm's PEP (power engine), and the real `QCOM2519` PEP fails to start (`CM_PROB_FAILED_ADD`) without full SM8250 clock/power tables. USB therefore only works as a host. (The phone has a USB 2.0 port, so nothing is lost on speed.)

<a id="touchscreen-munchfts"></a>
### Touchscreen (`munchfts`)
There is no working PEP on this platform, so Qualcomm's SPI/GPIO drivers cannot be used. Instead:

* **Firmware (`MunchTouchDxe`)** runs before Windows starts: it enables the QUP clocks (the `s_ahb` branch has hardware clock gating, which only *looks* like it is off), muxes the SPI pins (GPIO 8-11), powers the two touch rails through an **RPMh** request (pm8150l `ldoc1` 1.8 V and `ldoc10` 3.2 V; they are owned by RPMh and cannot be switched over SPMI; the vote goes through the APPS RSC DRV2 using addresses from the AOP command DB), releases reset (GPIO 33) and initialises the GENI serial engine (SPI mode 0, full-duplex opcode 3). It prints nothing unless something fails, and waits 1 s. Set `MUNCH_TOUCH_VERBOSE` in `MunchTouchDxe.c` for the full bring-up log.
* **ACPI** (`touch_fts.asl`): device `MFTS0001` exposing the SE4 registers and the GPIO 39 page. **`DSDT.aml` is a committed file**: after editing any `.asl`, run the *Build munch DSDT.aml* workflow and commit its output.
* **Windows driver (`windows/munchfts`)**: a KMDF driver that talks to SE4 directly, polls the FTS touch frame every 8 ms and reports up to 10 contacts through the Virtual HID Framework. Raw coordinates are 1/8 pixel (0..8639 x 0..19199). The CI workflow *Build munchfts* builds it for ARM64 (WDK from NuGet), test-signs it and produces `munchfts.sys`, `munchfts.inf`, `munchfts.cat` and `munchfts-test.cer`.
* **Installing the driver** (needs test signing, already set by the BCD steps above): add `munchfts-test.cer` to the *Trusted Root* and *Trusted Publishers* stores, then `pnputil /add-driver munchfts.inf /install` from an elevated prompt (reboot afterwards; the INF adds `vhf` as a lower filter). Driver log: `C:\Windows\Temp\munchfts.log`.
* Known gaps: polling instead of an interrupt, no sleep/resume handling, the outermost strip of the top edge is not reported by the chip, and the test certificate is self-signed.

<a id="wifi"></a>
### Wi-Fi (QCA6390)

* **Firmware (`MunchPcieDxe`)** runs before Windows starts: it powers the chip through RPMh, brings up PCIe root complex 0 and gives the chip access to memory. The hypervisor refuses a plain SMMU bypass, so the chip's streams go through a context bank without translation. That bank must accept 64-bit addresses, because most of the phone's RAM is above 4 GB: with a 32-bit bank the Windows driver stopped with code 10. The log is written to `\munch-pcie.log` on the ESP.
* **ACPI** (`pcie.asl`, `Mcfg.dsl`) describes the root complex to Windows, which then finds the chip as `PCI\VEN_17CB&DEV_1101`.
* **Installing the driver:** this repository does not contain it. Get `qcwlan6800sc8180.cab` (version **1.0.1700**) from `8180_CLS/200.0.70.0` in [WOA-Project/Qualcomm-Reference-Drivers](https://github.com/WOA-Project/Qualcomm-Reference-Drivers), unpack it into an empty folder (`expand qcwlan6800sc8180.cab -F:* C:\wlan`), then run `pnputil /add-driver C:\wlan\qcwlan6800sc8180.inf /install` from an elevated prompt. Use this version: 1.0.2000, 1.0.2140 and 1.0.2160 crashed Windows here. That was before the memory fix, and they have not been tried again.
* **Optional: the phone's own MAC address.** By default the driver makes up a generic address that changes at every start, so networks that only admit known devices may refuse it.
  1. In Android with root, read the phone's address: `su -c 'xxd -p /data/vendor/mac_addr/wlan.mac'` prints its 12 hex digits.
  2. In Windows, open Device Manager > the Qualcomm Wi-Fi adapter > Details > **Driver key**. It ends in a number such as `\0001`.
  3. In `regedit`, open that key under `HKLM\SYSTEM\CurrentControlSet\Control\Class`, add a string value named `MacAddress` with the address written as `xx:xx:xx:xx:xx:xx`, then restart Windows. To undo it, delete the value.

  The driver's "Network Address" setting (`NetworkAddress`) does not work for this: it only takes locally administered addresses and ignores a real one without a message.
* **Optional: the phone's own radio settings.** By default the driver uses generic ones. It looks for a file named `bdwlan.eff` first, so the signed driver package stays as it is.
  1. In Android with root, copy `/vendor/firmware_mnt/image/qca6390/bd_l11r.elf`. This is the file Android loads on the test phone; other variants may use another one.
  2. In Windows, save it as `C:\Windows\System32\drivers\bdwlan.eff` and restart. To undo it, delete that file.

  The driver's log confirms that it loads this file. The link speed stayed the same in one test; range has not been compared.
* Keep both to yourself: the address identifies your phone, and the file belongs to Qualcomm/Xiaomi. Neither is in this repository.
* Known gap:
  * **The Wi-Fi chip can access all of the phone's memory**, because the SMMU does not restrict it. A PC without an IOMMU behaves the same way, but Android on this phone is stricter.

See [docs/pcie-wifi-experiment.md](docs/pcie-wifi-experiment.md) for the full investigation.

The remaining reason for the fake PEP is unchanged: Qualcomm's closed `PmicDxe` (taken from a different product) asserts and bootloops on munch, so it stays disabled; keys are read directly by `MunchButtonsDxe` instead.

See [docs/touch-usb-investigation.md](docs/touch-usb-investigation.md) for the investigation notes.

---

## 🙋 Help wanted

This port is a one-person effort on one phone, and every piece so far (USB host, touch, clock, Wi-Fi) came from reading the Linux device tree and writing a small firmware driver plus a Windows driver. If you have a POCO F4 / Redmi K40S, you can help even without coding:

* **Try it and report back.** Open a [device test report](https://github.com/0xSelenicDove/edk2-msm-munch/issues/new?template=device-test-report.yml): which phone variant (RAM size, China or global model), which build, what worked and what did not.
* **Pick an open piece:** Bluetooth in Windows, touch edge calibration and sleep/resume, the shutdown `INTERNAL_POWER_ERROR`, audio. Issues labelled [`help wanted`](https://github.com/0xSelenicDove/edk2-msm-munch/labels/help%20wanted) say where to start.
* See [CONTRIBUTING.md](CONTRIBUTING.md) for how builds, device testing and the A/B slot flow work. CI builds the firmware, so you do not need a local EDK2 toolchain.
* Related project: [woa-installer](https://github.com/0xSelenicDove/woa-installer), the one-click dual-boot installer.

---

## 🤝 Acknowledgements & Credits

* [Renegade Project](https://github.com/edk2-porting/) & [Renegade Wiki](https://wiki.renegade-project.cn/)
* [msumro](https://github.com/msumro) for original POCO F4 device tree research
* [Gustave Monce](https://github.com/WOA-Project) and the DuoWOA / SurfaceDuoPkg Project
* [BigfootACA](https://github.com/BigfootACA) for SimpleInit
* [fxsheep](https://github.com/fxsheep) for early Snapdragon UEFI ports

---

## 📄 License
* Core EDK2 codebase: [BSD 2-Clause License](LICENSE)
* GPL drivers in `GPLDrivers/`: GNU General Public License v2
