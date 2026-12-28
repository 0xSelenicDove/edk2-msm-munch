# 小米 POCO F4 / Redmi K40S（`munch`）的 EDK2 UEFI 固件

[English](README.md) | **简体中文**

为 **POCO F4 / Redmi K40S（代号 `munch`，骁龙 870 / SM8250-AC）** 提供 Tianocore EDK2 UEFI 固件和双系统启动，让 **Windows 11 ARM64 与 Android 双系统** 共存。基于 edk2-msm / Renegade Project 的工作。

> [!WARNING]
> 开发中的项目。刷机有风险，请先备份 `boot_a`。UEFI 只装进 **B 槽**，Android 保留在 **A 槽**，出问题随时可以切回去。

## 当前状态

| 功能 | 状态 | 说明 |
| :--- | :--- | :--- |
| UEFI 启动、开机菜单 | 🟢 可用 | 音量键 / 电源键由 `MunchButtonsDxe` 直接读取 PM8150；可在菜单里"切换到另一个槽"回到 Android |
| Windows 11 ARM 桌面 | 🟢 可用 | 能进入桌面，自动登录 |
| 屏幕 (GOP) / UFS 存储 | 🟢 可用 | 1080×2400 |
| USB-C 主机模式 | 🟢 可用 | 鼠标、键盘、USB 网卡可用（通过 Windows 自带 xHCI 驱动）。插入 USB 设备时自动供电，插入充电器时自动充电。已知限制：扩展坞先接手机、后接电源时不会给手机充电；请先给扩展坞接电源，再连接手机。USB 设备模式 / 数据角色切换暂不可用 |
| 触摸屏 | 🟢 可用 | FocalTech FTS，固件 `MunchTouchDxe` + ACPI `MFTS0001` + Windows 驱动 `munchfts`；顶部边缘约 25 px 较难触到，暂无休眠恢复 |
| 日期和时间 | 🟢 可用 | `MunchClockDxe` 读取 PMIC RTC 计数器加上 ESP 上的偏移文件；`tools/windows/munch-clock-sync.ps1` 在 Windows 中保持偏移最新 |
| Wi-Fi | 🟢 可用（新） | QCA6390（PCIe）。固件 `MunchPcieDxe` + ACPI + 高通驱动 1.0.1700（需手动安装，见下文）。仅在一台手机上测试过：5 GHz、Wi-Fi 6、WPA2-Enterprise；短时间睡眠后可正常使用；长时间使用、长时间睡眠和速度尚未测试 |
| 蓝牙 | 🟡 研究中 | 同一颗 QCA6390，走 UART；Windows 驱动依赖 PEP |
| Windows 电量 / 充电显示 | 🟢 可用（新） | 标准 ACPI 电池与充电器（`battery.asl`），直接读取 I2C 电量计，使用 Windows 自带驱动即可。仅在一台手机上测试。显示的是电量计原始电量，可能比 Android 低几个百分点。插拔充电器时图标会随之更新。不支持 67 W 快充（需要小米的电荷泵软件） |
| 蜂窝网络 | 🔴 困难 | 外置 SDX55 基带（PCIe/MHI），暂时请用 USB 共享网络或网线 |
| NFC | 🟠 有望实现 | NXP 芯片，接在普通 I2C 总线上；Windows 自带 NFC 协议支持，自行编写一个小驱动可能就够了。尚未开始，也未测试。详见[调查记录（英文）](docs/fingerprint-nfc-investigation.md#nfc) |
| 指纹识别 | 🔴 不支持 | 电源键内的 FPC 或 Goodix 传感器看来只能由手机安全区（TrustZone）中的厂商闭源程序读取。自行编写驱动需要逆向该程序，因此暂无计划。请使用 PIN 或密码；电源键本身可正常使用。详见[调查记录（英文）](docs/fingerprint-nfc-investigation.md#fingerprint) |
| GPU / 音频 / 传感器 / 摄像头 | ⚪ 未开始 | 需要 ACPI 节点和驱动 |

## 安装

最简单的方式是 **[woa-installer](https://github.com/0xSelenicDove/woa-installer)**（Windows / macOS 图形界面，也有命令行），通过 USB 完成整个双系统流程。

**需要：** 已解锁 Bootloader、Magisk root（给 `adb shell` 授权超级用户）、开启 USB 调试、**Windows 11 ARM64 ISO**，以及 [Releases](https://github.com/0xSelenicDove/edk2-msm-munch/releases) 里的 `uefi-installer-munch.zip`（安装器也可以直接从本仓库下载最新版）。

1. 从 [woa-installer releases](https://github.com/0xSelenicDove/woa-installer/releases) 下载安装器。
2. 连接手机，运行向导，选择 ISO 和 UEFI 压缩包，按提示操作。如果 `esp` / `win` 分区不存在，它可以创建（会清除用户数据，需要你确认）。
3. 先通过只读的预检查，再安装。Android 保持在 A 槽，UEFI 装入 B 槽，手机重启进入 Windows。
4. 首次启动自动完成设置并登录（用户 `user`，空密码）。
5. 之后切换系统：开机画面出现后轻点音量上键进入 UEFI 菜单，选 **Boot Manager → Reboot to other slot**；或在电脑上运行 `tools/munch-switch-os.sh windows|android`。

> [!NOTE]
> 最后一次关机 / 重启时 Windows 会蓝屏 `INTERNAL_POWER_ERROR`（已知的固件问题，不影响数据）。长按电源键重启即可。
>
> 短按电源键可让 Windows 睡眠并再次唤醒；USB 鼠标也能唤醒，触摸不行。请在 Windows 中将电源键设为“睡眠”，不要设为“关机”。这只是浅度待机，并非深度睡眠，耗电会比 Android 睡眠时快。
>
> 随机出现的 `CLOCK_WATCHDOG_TIMEOUT` 蓝屏已修复：引导镜像中 Android 内核所在的 64 MB 内存现在已保留，不再交给 Windows 使用。
>
> 请使用 **安装器 ZIP**（boot header v3）；单独的 `boot-munch.img` 会被 Bootloader 拒绝。

### Wi-Fi 驱动

本仓库不包含该驱动。请从 [WOA-Project/Qualcomm-Reference-Drivers](https://github.com/WOA-Project/Qualcomm-Reference-Drivers) 的 `8180_CLS/200.0.70.0` 目录下载 `qcwlan6800sc8180.cab`（版本 **1.0.1700**），解压到空文件夹（`expand qcwlan6800sc8180.cab -F:* C:\wlan`），然后在管理员命令提示符中运行 `pnputil /add-driver C:\wlan\qcwlan6800sc8180.inf /install`。请使用这个版本：在内存问题修复之前，1.0.2000 / 1.0.2140 / 1.0.2160 会导致 Windows 蓝屏，之后还没有重新测试。

**可选：使用手机自己的 MAC 地址。** 默认情况下，驱动会生成一个通用地址，而且每次启动都会变化，只允许已登记设备的网络可能会拒绝连接。

1. 在已 root 的 Android 中运行 `su -c 'xxd -p /data/vendor/mac_addr/wlan.mac'`，得到手机地址的 12 位十六进制数字。
2. 在 Windows 的设备管理器中打开高通 Wi-Fi 网卡 > 详细信息 > **驱动程序密钥**，其末尾是类似 `\0001` 的编号。
3. 在 `regedit` 中打开 `HKLM\SYSTEM\CurrentControlSet\Control\Class` 下对应的项，新建名为 `MacAddress` 的字符串值，内容写成 `xx:xx:xx:xx:xx:xx`，然后重启 Windows。删除该值即可恢复。

驱动的“Network Address”设置（`NetworkAddress`）不适用：它只接受本地管理地址，会直接忽略真实地址，且没有任何提示。

**可选：使用手机自己的射频参数。** 默认使用通用参数。驱动会优先查找名为 `bdwlan.eff` 的文件，因此无需改动已签名的驱动包。

1. 在已 root 的 Android 中复制 `/vendor/firmware_mnt/image/qca6390/bd_l11r.elf`。这是测试手机上 Android 加载的文件，其他版本的手机可能不同。
2. 在 Windows 中将其保存为 `C:\Windows\System32\drivers\bdwlan.eff`，然后重启。删除该文件即可恢复。

驱动日志确认已加载该文件。一次测试中连接速率没有变化，信号覆盖范围尚未比较。

请不要公开这两样东西：地址可以识别你的手机，射频文件属于高通/小米。本仓库不包含它们。

已知不足：

* SMMU 没有限制 Wi-Fi 芯片，**它可以访问手机的全部内存**。

详细过程见 [docs/pcie-wifi-experiment.md](docs/pcie-wifi-experiment.md)（英文）。

如果手机卡住：同时按住 **电源键 + 音量下键** 10–15 秒进入 fastboot，然后 `fastboot set_active a` 回到 Android。

## 欢迎帮忙

这是一个单人维护、只有一台测试机的项目。如果你有 POCO F4 / Redmi K40S，即使不会写代码也能帮上忙：

* **试用并反馈**：提交一份[设备测试报告](https://github.com/0xSelenicDove/edk2-msm-munch/issues/new?template=device-test-report.yml)（机型、内存版本、国行/国际版、固件版本、哪些能用）。
* **认领任务**：[带 `help wanted` 标签的 Issue](https://github.com/0xSelenicDove/edk2-msm-munch/labels/help%20wanted)，例如蓝牙、触摸边缘校准、音频。
* 开发和测试流程见 [CONTRIBUTING.md](CONTRIBUTING.md)。固件由 GitHub Actions 构建，不需要本地 EDK2 工具链。

## 致谢

[Renegade Project](https://github.com/edk2-porting/)、[msumro](https://github.com/msumro)、[Gustave Monce / WOA-Project](https://github.com/WOA-Project)、[BigfootACA](https://github.com/BigfootACA)、[fxsheep](https://github.com/fxsheep)。

许可证：核心 EDK2 为 BSD 2-Clause；`GPLDrivers/` 下为 GPL v2。
