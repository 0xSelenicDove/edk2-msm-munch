# 小米 POCO F4 / Redmi K40S（`munch`）的 EDK2 UEFI 固件

[English](README.md) | **简体中文**

**[项目 Wiki](https://github.com/0xSelenicDove/edk2-msm-munch/wiki#简体中文指南)** · [安装指南](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/安装指南) · [故障排除](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/故障排除) · [硬件支持状态](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/硬件支持状态)

<div align="center">

![GitHub Workflow Status](https://img.shields.io/github/actions/workflow/status/0xSelenicDove/edk2-msm-munch/build-munch.yml?branch=master&label=Build%20UEFI)
![GitHub Release](https://img.shields.io/github/v/release/0xSelenicDove/edk2-msm-munch?label=Latest%20Release)
![License](https://img.shields.io/badge/License-BSD--2--Clause-blue.svg)

**为小米 POCO F4 / Redmi K40S（代号 `munch`，高通骁龙 870 / SM8250-AC）打造的高性能 Tianocore EDK2 UEFI 环境和双系统引导程序。**

</div>

---

## 📱 支持的设备

| 参数 | 规格 |
| :--- | :--- |
| **机型** | 小米 POCO F4 / Redmi K40S |
| **代号** | `munch` / `munch_in` |
| **SoC** | 高通骁龙 870 5G（`SM8250-AC`） |
| **CPU 架构** | ARM64（`aarch64` / Cortex-A77 + Cortex-A55） |
| **内存** | 6GB / 8GB / 12GB LPDDR5 |
| **屏幕** | 1080 × 2400 AMOLED（60Hz GOP 帧缓冲） |
| **Android 固件** | 小米 HyperOS 1.0 / MIUI 13 和 14（Android 13 / 14 GKI 内核） |
| **目标系统** | Microsoft Windows 11 ARM64（Build 22621+）、Linux、Android 双系统 |

---

## ✨ 功能与改进

* **可启动 Windows 11 ARM64 并进入桌面**，使用 A/B 槽方案。
* **按键可用的启动菜单：** 高通的 `PmicDxe`/`ButtonsDxe` 在 munch 上无法工作，因此由一个小驱动（`MunchButtonsDxe`）直接从 PM8150 读取音量键和电源键。
* **Android ⇄ Windows 切换：** 默认启动 Windows；UEFI Boot Manager 中的 *Reboot to other slot* 选项可切换到 Android。
* **原生文件系统驱动：** `NtfsDxe`、`FatPkg`（`EnhancedFatDxe`）、`ExfatDxe`、`Ext2Dxe`。
* **直接加载 Windows ARM：** BDS 会在已挂载的文件系统中查找 `\EFI\Microsoft\Boot\bootmgfw.efi`。
* **USB 主机模式可用：** `MunchOtgDxe` 为接口供电（VBUS），`MunchUsbDxe` 在 Windows 启动前将 USB 控制器初始化为主机模式，因此 **USB 鼠标/键盘可在 Windows 中使用**，走的是 Windows 标准 xHCI 驱动。
* **触摸屏可用：** `MunchTouchDxe` 为 FocalTech 控制器供电并初始化（RPMh 电源、复位、SPI 引擎），再由一个小型 Windows 驱动 `munchfts`（`windows/munchfts`）以 10 点 HID 触摸屏的形式向 Windows 上报触摸。详见[触摸屏](docs/windows-hardware-notes.zh-CN.md#touchscreen-munchfts)。
* **Wi-Fi 可用：** `MunchPcieDxe` 为 QCA6390 供电、建立 PCIe 链路并允许它访问内存，这样高通的 Windows 驱动就能运行它。详见 [Wi-Fi](docs/windows-hardware-notes.zh-CN.md#wifi)。
* **蓝牙已在测试机上可用，但还需要本项目无法提供的文件：** `MunchBtDxe` 为 QCA6390 的蓝牙部分供电，`munchuart`（`windows/munchuart`）是它在 Windows 中的串口驱动。此外 Windows 还需要打过补丁的高通驱动和芯片固件，仓库中没有收录。你可以自己准备这些文件，再用脚本生成驱动包。详见[蓝牙](docs/windows-hardware-notes.zh-CN.md#bluetooth-qca6390)。
* **随机出现的 `CLOCK_WATCHDOG_TIMEOUT` 蓝屏已修复：** 此前，引导镜像中 Android 内核所在的内存也交给了 Windows 使用。其中有一页（`0xA2200000`，内核的 RTIC 表），任何 CPU 核心一旦清零它就会卡死。现在这 64 MB 区域已保留；以前每次必崩的 `sfc /scannow` 也能跑完了。
* **安静启动：** 只显示徽标和启动菜单提示，驱动状态文字已关闭（`MUNCH_QUIET_BOOT`）。

---

## 🙋 欢迎帮忙

这是一个单人维护、只有一台测试机的项目。到目前为止的每一部分（USB 主机、触摸、时钟、Wi-Fi、蓝牙）都是通过阅读 Linux 设备树，再编写一个小型固件驱动和一个 Windows 驱动实现的。如果你有 POCO F4 / Redmi K40S，即使不会写代码也能帮上忙：

* **试用并反馈。** 提交一份[设备测试报告](https://github.com/0xSelenicDove/edk2-msm-munch/issues/new?template=device-test-report-zh-CN.yml)：手机版本（内存大小、国行/国际版）、使用的构建、哪些能用、哪些不能用。
* **认领任务：** 在其他手机上测试蓝牙、触摸边缘校准和睡眠/恢复、关机时的 `INTERNAL_POWER_ERROR`、音频。带有 [`help wanted`](https://github.com/0xSelenicDove/edk2-msm-munch/labels/help%20wanted) 标签的 Issue 说明了从哪里入手。
* 构建、真机测试和 A/B 槽流程见 [CONTRIBUTING.md](CONTRIBUTING.md)。固件由 CI 构建，不需要本地 EDK2 工具链。
* 相关项目：[woa-installer](https://github.com/0xSelenicDove/woa-installer)，一键双系统安装器。

---

## 🤝 致谢

* [Renegade Project](https://github.com/edk2-porting/) 和 [Renegade Wiki](https://wiki.renegade-project.cn/)
* [msumro](https://github.com/msumro)：最初的 POCO F4 设备树研究
* [Gustave Monce](https://github.com/WOA-Project) 以及 DuoWOA / SurfaceDuoPkg 项目
* [BigfootACA](https://github.com/BigfootACA)：SimpleInit
* [fxsheep](https://github.com/fxsheep)：早期的骁龙 UEFI 移植

---

## 📄 许可证
* EDK2 核心代码：[BSD 2-Clause License](LICENSE)
* `GPLDrivers/` 中的 GPL 驱动：GNU General Public License v2
