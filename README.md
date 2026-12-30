# EDK2 UEFI Firmware for Xiaomi POCO F4 / Redmi K40S (`munch`)

**English** | [简体中文](README.zh-CN.md)

**[Project wiki](https://github.com/0xSelenicDove/edk2-msm-munch/wiki)** · [Installation](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/Installation) · [Troubleshooting](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/Troubleshooting) · [Hardware Status](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/Hardware-Status)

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

* **Boots Windows 11 ARM64 to the desktop** with the A/B slot setup.
* **Boot menu with working buttons:** a small driver (`MunchButtonsDxe`) reads Volume Up/Down and Power straight from the PM8150, because Qualcomm's `PmicDxe`/`ButtonsDxe` do not work on munch.
* **Android ⇄ Windows choice:** Windows starts by default; the UEFI Boot Manager has a *Reboot to other slot* entry that switches to Android.
* **Native File System Drivers:** `NtfsDxe`, `FatPkg` (`EnhancedFatDxe`), `ExfatDxe`, `Ext2Dxe`.
* **Direct Windows ARM Loader:** BDS detects `\EFI\Microsoft\Boot\bootmgfw.efi` on the mounted filesystems.
* **USB host works:** `MunchOtgDxe` powers the port (VBUS) and `MunchUsbDxe` brings the USB controller up in host mode before Windows starts, so a **USB mouse/keyboard works in Windows** through Windows' standard xHCI driver.
* **Touchscreen works:** `MunchTouchDxe` powers the FocalTech controller (RPMh rails, reset, SPI engine) and a small Windows driver, `munchfts` (`windows/munchfts`), reports touches to Windows as a 10-point HID touchscreen. See [Touchscreen](docs/windows-hardware-notes.md#touchscreen-munchfts).
* **Wi-Fi works:** `MunchPcieDxe` powers the QCA6390, brings up its PCIe link and lets it reach memory, so Qualcomm's Windows driver can run it. See [Wi-Fi](docs/windows-hardware-notes.md#wifi).
* **Bluetooth works on the test phone, but needs files this project cannot provide:** `MunchBtDxe` powers the Bluetooth side of the QCA6390 and `munchuart` (`windows/munchuart`) is its serial port in Windows. On top of that, Windows needs a patched Qualcomm driver and the chip's firmware, which are not included. A script builds the driver package from files that you supply. See [Bluetooth](docs/windows-hardware-notes.md#bluetooth-qca6390).
* **Random `CLOCK_WATCHDOG_TIMEOUT` crashes fixed:** Windows was given the memory where the Android kernel of the boot image loads. One page there (`0xA2200000`, the kernel's RTIC table) freezes any CPU core that clears it. That 64 MB area is now reserved, and `sfc /scannow`, which used to crash every time, finishes.
* **Quiet start:** only the logo and the boot menu hint; driver status text is switched off (`MUNCH_QUIET_BOOT`).

---

## 🙋 Help wanted

This port is a one-person effort on one phone, and every piece so far (USB host, touch, clock, Wi-Fi, Bluetooth) came from reading the Linux device tree and writing a small firmware driver plus a Windows driver. If you have a POCO F4 / Redmi K40S, you can help even without coding:

* **Try it and report back.** Open a [device test report](https://github.com/0xSelenicDove/edk2-msm-munch/issues/new?template=device-test-report.yml): which phone variant (RAM size, China or global model), which build, what worked and what did not.
* **Pick an open piece:** Bluetooth testing on other phones, touch edge calibration and sleep/resume, the shutdown `INTERNAL_POWER_ERROR`, audio. Issues labelled [`help wanted`](https://github.com/0xSelenicDove/edk2-msm-munch/labels/help%20wanted) say where to start.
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
