# 小米 POCO F4 / Redmi K40S（`munch`）的 EDK2 UEFI 固件

[English](README.md) | **简体中文**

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

* **可启动 Windows 11 ARM64 并进入桌面**，使用下文的 A/B 槽方案。
* **按键可用的启动菜单：** 高通的 `PmicDxe`/`ButtonsDxe` 在 munch 上无法工作，因此由一个小驱动（`MunchButtonsDxe`）直接从 PM8150 读取音量键和电源键。
* **Android ⇄ Windows 切换：** 默认启动 Windows；UEFI Boot Manager 中的 *Reboot to other slot* 选项可切换到 Android。
* **原生文件系统驱动：** `NtfsDxe`、`FatPkg`（`EnhancedFatDxe`）、`ExfatDxe`、`Ext2Dxe`。
* **直接加载 Windows ARM：** BDS 会在已挂载的文件系统中查找 `\EFI\Microsoft\Boot\bootmgfw.efi`。
* **USB 主机模式可用：** `MunchOtgDxe` 为接口供电（VBUS），`MunchUsbDxe` 在 Windows 启动前将 USB 控制器初始化为主机模式，因此 **USB 鼠标/键盘可在 Windows 中使用**，走的是 Windows 标准 xHCI 驱动。
* **触摸屏可用：** `MunchTouchDxe` 为 FocalTech 控制器供电并初始化（RPMh 电源、复位、SPI 引擎），再由一个小型 Windows 驱动 `munchfts`（`windows/munchfts`）以 10 点 HID 触摸屏的形式向 Windows 上报触摸。详见[触摸屏](#touchscreen-munchfts)。
* **Wi-Fi 可用：** `MunchPcieDxe` 为 QCA6390 供电、建立 PCIe 链路并允许它访问内存，这样高通的 Windows 驱动就能运行它。详见 [Wi-Fi](#wifi)。
* **随机出现的 `CLOCK_WATCHDOG_TIMEOUT` 蓝屏已修复：** 此前，引导镜像中 Android 内核所在的内存也交给了 Windows 使用。其中有一页（`0xA2200000`，内核的 RTIC 表），任何 CPU 核心一旦清零它就会卡死。现在这 64 MB 区域已保留；以前每次必崩的 `sfc /scannow` 也能跑完了。
* **安静启动：** 只显示徽标和启动菜单提示，驱动状态文字已关闭（`MUNCH_QUIET_BOOT`）。

---

## 🎮 启动菜单与按键

| 按键 | 作用 |
| :--- | :--- |
| **音量上键** | 在开机画面（"Press any side button for Boot Options"，约 5 秒）期间轻点，进入 UEFI 主界面 |
| **音量下键** | 向下移动光标 |
| **电源键** | 确认选择 |

在主界面选择 **Boot Manager**。常用选项：

* **Windows Boot Manager**：立即启动 Windows。
* **Reboot to other slot**：切换到 Android（A 槽）并重启。

如果不做任何操作，开机画面结束后会启动 Windows。

> [!NOTE]
> 开机时长按音量上键会被手机自带的 Bootloader 截获（进入 Recovery）。请在开机画面的文字出现*之后*再轻点。

---

## 🚀 安装

> [!WARNING]
> 刷机有风险，请先备份 `boot_a`。UEFI 只装进 **B 槽**，Android 保留在 **A 槽**，出问题时可以切回去。

最简单的方式是 **[woa-installer](https://github.com/0xSelenicDove/woa-installer)**，这是一个 Windows/macOS 应用（也有 Python 命令行版），通过 USB 完成整个双系统流程。它已在 munch 上完整测试过：安装 Windows、将 UEFI 安装到另一个槽并启动，Windows 无需人工操作即可进入桌面。

**需要：** 已解锁 Bootloader、Magisk root（给 `adb shell` 用户授予超级用户权限）、开启 USB 调试、**Windows 11 ARM64 ISO**，以及 [Releases](https://github.com/0xSelenicDove/edk2-msm-munch/releases) 里的 `uefi-installer-munch.zip`（也可以让安装器指向本仓库，由它下载最新的压缩包）。

1. 从 [woa-installer releases](https://github.com/0xSelenicDove/woa-installer/releases) 下载 `woa-installer-macos.dmg` 或 `woa-installer-windows.exe`（未签名：macOS 请右键 > 打开；Windows SmartScreen 请选择"更多信息 > 仍要运行"）。
2. 连接手机，运行向导，选择 ISO 和 UEFI 压缩包（或填写 `0xSelenicDove/edk2-msm-munch` 作为仓库），按提示操作。如果 `esp`/`win` 分区还不存在，它可以创建（会清除用户数据，并会请你确认）。
3. 先通过只读的**预检查**，再安装。原厂 Android 在 **A 槽**中保持不变；UEFI 装入 B 槽，手机重启进入 Windows。
4. 首次启动会自动完成设置并登录（用户 `user`，空密码）。
5. 之后切换系统：使用启动菜单（*Reboot to other slot*），或在电脑上运行 `tools/munch-switch-os.sh windows|android`。

等效的命令行：`python3 woa_installer.py --iso Win11_ARM64.iso --repo 0xSelenicDove/edk2-msm-munch`。

如果手机卡住：同时按住**电源键 + 音量下键** 10–15 秒进入 fastboot，然后运行 `fastboot set_active a` 和 `fastboot reboot` 回到 Android。

> [!NOTE]
> 在关机/重启的最后一步，Windows 会出现 `INTERNAL_POWER_ERROR` 蓝屏（已知的固件问题）。长按电源键重启即可，安装不受影响。如果 Windows 安装程序的首次启动失败，请重新安装，不要反复重试。
>
> 短按电源键可让 Windows 睡眠并再次唤醒；USB 鼠标也能唤醒，触摸不行。请在 Windows 中将电源键设为**睡眠**，不要设为**关机**。这只是浅度待机，并非深度睡眠，耗电会比 Android 睡眠时快。

<details>
<summary>手动安装（A/B 槽双系统）</summary>

1. 手机已解锁 Bootloader，已有 Magisk/root，Windows 11 ARM64 已安装在 `sda36`（NTFS），ESP 在 `sda35`。
2. 先**备份** `boot_a`（`dd if=/dev/block/bootdevice/by-name/boot_a of=/sdcard/boot_a_stock.img`）。
3. 从[最新正式版](https://github.com/0xSelenicDove/edk2-msm-munch/releases/latest) 下载 `uefi-installer-munch.zip` 并推送到手机。（标记为 *Pre-release* 的是最新代码的构建，可能未经测试。）
4. 以 root 身份将 `boot_a` 复制到 `boot_b`，然后针对 B 槽运行安装器：
   ```bash
   dd if=/dev/block/bootdevice/by-name/boot_a of=/dev/block/bootdevice/by-name/boot_b bs=1M
   mkdir -p /data/local/tmp/installer && unzip -o /data/local/tmp/uefi-installer.zip -d /data/local/tmp/installer
   cd /data/local/tmp/installer && chmod -R 755 .
   sed -i 's/^slot=.*/slot=_b/' META-INF/com/google/android/update-binary
   sh META-INF/com/google/android/update-binary dummy 1 /data/local/tmp/uefi-installer.zip
   ```
5. 启动 B 槽：`fastboot set_active b && fastboot reboot`。

</details>

---

### 推荐的 BCD 配置
用于快速、干净、无报错的启动：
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

## 🛠️ 故障排除

### 1. Windows 徽标之后立即出现错误 `0xc000000f`
* **原因：** 如果 `sda35`（FAT32 ESP）和 `sda36`（NTFS）上都有 `\Windows\` 目录，BCD 的 `locate` 会先匹配到 35 号分区，导致空间不足并缺少子系统文件。
* **解决：** 保持 `sda35` 干净，**只保留 `/EFI/`**，让内置的 `NtfsDxe` 驱动直接挂载 `sda36`。

### 2. 错误 `0xc0e90002`（代码完整性校验失败）
* **解决：** 确认 BCD 中已设置 `testsigning Yes` 和 `nointegritychecks Yes`，并且 `DriverStore` 中的离线驱动包有有效的目录（catalog）关联。

### 3. `MEMORY_MANAGEMENT` 蓝屏 / Windows 卡在加载圆圈
* 请直接使用 `master` 的构建。这里的内存映射保持了能够进入桌面的布局。
* **不要**在未经测试的情况下限制内存或修改内存映射：调试期间，限制为 4 GB 的映射和一个手工合并的 USB/菜单构建都卡在了加载圆圈。
* 在 `PlatformMemoryMapLib` 中保留 `0xA0000000`–`0xA3FFFFFF`。它看起来像空闲内存，但其中存放着 Android 内核及其 RTIC 表，Windows 清零那一页时会卡死。

---

## 📊 当前状态（POCO F4 上的 Windows 11 ARM）

> [!WARNING]
> **仍在开发中。** Windows 可以进入桌面，**USB 鼠标/键盘可用**，**触摸屏可用**（需要 `munchfts` 驱动，见下文），**Wi-Fi 可用**（需要高通的驱动，见下文），并且可以在开机时切换 Android 和 Windows。

| 功能 | 状&#8288;态&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; | 说明 |
| :--- | :--- | :--- |
| **UEFI 固件 / 启动** | 🟢 **可用** | 可启动，挂载 ESP + NTFS，启动 Windows |
| **启动菜单 + 按键** | 🟢 **可用** | 通过 `MunchButtonsDxe` 使用音量上/下键和电源键；通过 A/B 槽切换 Android ⇄ Windows |
| **屏幕（GOP 帧缓冲）** | 🟢 **可用** | 1080 × 2400 帧缓冲，位于 `0x9c000000` |
| **UFS 存储** | 🟢 **可用** | `ufs.asl` |
| **USB-C 主机模式（鼠标/键盘/USB 网卡）** | 🟢 **可用** | 固件将控制器初始化为主机模式；Windows 使用自带的 xHCI 驱动（`PNP0D10`）。手机接口的硬件为 USB 2.0 |
| **USB-C 供电（VBUS/OTG）** | 🟢 **可用** | `MunchOtgDxe` 启用 PM8150B 的 OTG 升压。进入 Windows 后，`battery.asl` 会在接入 USB 设备时开启供电，在接入充电器或接口空闲时关闭，因此两者都可以随时插入。已知限制：扩展坞连接手机**之后**才接通自身电源时，不会给手机充电。请先给扩展坞接电源，再连接手机（或重新连接） |
| **USB-C 设备模式 / 角色切换** | 🔴 **不可用** | 需要 Type-C 管理器和真正的 PEP（见下文） |
| **触摸屏** | 🟢 **可用** | FocalTech FTS，走 SPI（QUP SE4）。固件 `MunchTouchDxe` + ACPI `MFTS0001` + Windows 驱动 `munchfts`（VHF 触摸屏）。顶部边缘最外侧约 25 px 较难触到；暂不支持睡眠/恢复 |
| **日期和时间** | 🟢 **可用** | `MunchClockDxe` 根据 PMIC RTC 计数器和保存在 ESP 上的偏移量（`\EFI\munch\clock.txt`）设置时钟；`tools/windows/munch-clock-sync.ps1` 在 Windows 中保持该偏移量为最新 |
| **Wi-Fi** | 🟢 **可用（新）** | QCA6390，走 PCIe。固件 `MunchPcieDxe` + ACPI + 高通驱动 1.0.1700，需手动安装。仅在一台手机上测试过：5 GHz、Wi-Fi 6、WPA2-Enterprise。短时间睡眠后可正常使用。长时间使用、长时间睡眠和速度尚未测试；已知不足见 [Wi-Fi](#wifi) |
| **蓝牙** | 🟡 **研究中** | 同一颗 QCA6390，走 UART；Windows 驱动依赖 PEP |
| **Windows 中的电量 / 充电显示** | 🟢 **可用（新）** | 标准 ACPI 电池与充电器（`battery.asl`），直接读取 I2C 电量计；使用 Windows 自带驱动即可。仅在一台手机上测试过。显示的是电量计原始电量，可能比 Android 平滑处理后的数值低几个百分点。图标通过充电器的中断随插拔更新。不支持 67 W 快充：这需要小米的电荷泵软件 |
| **蜂窝网络** | 🔴 **不支持** | 外置 SDX55 基带，走 PCIe/MHI；Windows 的蜂窝网络组件需要集成式基带。暂时请使用 USB 共享网络或有线网卡 |
| **NFC** | 🟠 **有望实现** | NXP 芯片，接在普通 I2C 总线上；Windows 自带 NFC 协议支持，自行编写一个小驱动可能就够了。尚未开始，也未测试。详见[调查记录（英文）](docs/fingerprint-nfc-investigation.md#nfc) |
| **指纹识别** | 🔴 **不支持** | 电源键内的 FPC 或 Goodix 传感器看来只能由手机安全区（TrustZone）中的厂商闭源程序读取。自行编写驱动需要逆向该程序，因此暂无计划。请使用 PIN 或密码；电源键本身可正常使用。详见[调查记录（英文）](docs/fingerprint-nfc-investigation.md#fingerprint) |
| **GPU / 音频 / 传感器 / 摄像头** | ⚪ **未开始** | 需要目前还没有的 ACPI 节点和驱动 |

### USB 主机模式是如何实现的
* Bootloader 结束后，USB 控制器仍处于通电状态，大部分时钟也在运行，但它处于**设备模式**，且 `mock_utmi_clk` 是关闭的。高通自己的 USB 初始化驱动（`UsbConfigDxe`）在这个平台上从不运行，因为它在等待一个没有任何组件提供的协议。
* Bootloader 只在 fastboot 模式下配置 USB 2.0 PHY，因此 `MunchUsbDxe` 每次启动时还会执行 Linux 的 Synopsys-femto PHY 初始化（使用设备树中 munch 的调校值）；否则鼠标只在刚刷机后可用，重启一次就会失效（Windows 记录 *port reset failed*）。
* `MunchUsbDxe`（固件）启用 UTMI 时钟，选择 UTMI 作为 PIPE 时钟（接口仅支持 USB 2.0，因此不需要 USB 3.0 PHY；与 Linux 的 `dwc3_qcom_select_utmi_clk` 做法相同），停止设备控制器，并将核心切换到主机模式。只有未启用 `MUNCH_QUIET_BOOT` 的构建才会输出它的状态信息。
* DSDT 将 `USB0` 声明为普通的 ACPI xHCI（`PNP0D10`）。高通的 `qcxhcifilter` 驱动（`QCOM25A6`）会让 Windows 卡死并报 `CLOCK_WATCHDOG_TIMEOUT`，因此没有使用。
* Windows 自己的 USB-C 组件也没有使用：Type-C 端口管理器和 URS 角色切换依赖高通的 PEP（电源引擎），而真正的 `QCOM2519` PEP 在缺少完整 SM8250 时钟/电源表时无法启动（`CM_PROB_FAILED_ADD`）。因此 USB 只能作为主机使用。（手机接口本来就是 USB 2.0，速度上没有损失。）

<a id="touchscreen-munchfts"></a>
### 触摸屏（`munchfts`）
这个平台没有可用的 PEP，因此无法使用高通的 SPI/GPIO 驱动。替代方案如下：

* **固件（`MunchTouchDxe`）** 在 Windows 启动前运行：启用 QUP 时钟（`s_ahb` 分支带有硬件时钟门控，只是*看起来*像关闭了），复用 SPI 引脚（GPIO 8-11），通过 **RPMh** 请求为两路触摸电源供电（pm8150l 的 `ldoc1` 1.8 V 和 `ldoc10` 3.2 V；它们归 RPMh 管理，无法通过 SPMI 开关；请求经由 APPS RSC DRV2 发出，地址取自 AOP command DB），释放复位（GPIO 33），并初始化 GENI 串行引擎（SPI mode 0，全双工 opcode 3）。除非出错，否则不输出任何信息，并会等待 1 秒。如需完整的初始化日志，请在 `MunchTouchDxe.c` 中设置 `MUNCH_TOUCH_VERBOSE`。
* **ACPI**（`touch_fts.asl`）：设备 `MFTS0001`，提供 SE4 寄存器和 GPIO 39 所在页。**`DSDT.aml` 是提交到仓库中的文件**：修改任何 `.asl` 之后，请运行 *Build munch DSDT.aml* 工作流并提交其输出。
* **Windows 驱动（`windows/munchfts`）**：一个直接访问 SE4 的 KMDF 驱动，每 8 ms 轮询一次 FTS 触摸帧，并通过 Virtual HID Framework 上报最多 10 个触点。原始坐标的单位为 1/8 像素（0..8639 x 0..19199）。CI 工作流 *Build munchfts* 为 ARM64 构建它（WDK 来自 NuGet），进行测试签名，并生成 `munchfts.sys`、`munchfts.inf`、`munchfts.cat` 和 `munchfts-test.cer`。
* **安装驱动**（需要测试签名，上文的 BCD 步骤已设置）：将 `munchfts-test.cer` 添加到*受信任的根证书颁发机构*和*受信任的发布者*，然后在管理员命令提示符中运行 `pnputil /add-driver munchfts.inf /install`（完成后重启；该 INF 会将 `vhf` 添加为下层筛选驱动）。驱动日志：`C:\Windows\Temp\munchfts.log`。
* 已知不足：使用轮询而非中断，没有处理睡眠/恢复，芯片不上报顶部边缘最外侧的一条区域，测试证书为自签名。

<a id="wifi"></a>
### Wi-Fi（QCA6390）

* **固件（`MunchPcieDxe`）** 在 Windows 启动前运行：通过 RPMh 为芯片供电，初始化 PCIe 根复合体 0，并允许芯片访问内存。Hypervisor 不允许直接旁路 SMMU，因此芯片的数据流会经过一个不做地址转换的 context bank。该 bank 必须接受 64 位地址，因为手机的大部分内存位于 4 GB 以上：使用 32 位 bank 时，Windows 驱动会以代码 10 停止。日志写入 ESP 上的 `\munch-pcie.log`。
* **ACPI**（`pcie.asl`、`Mcfg.dsl`）向 Windows 描述根复合体，随后 Windows 会将芯片识别为 `PCI\VEN_17CB&DEV_1101`。
* **安装驱动：** 本仓库不包含该驱动。请从 [WOA-Project/Qualcomm-Reference-Drivers](https://github.com/WOA-Project/Qualcomm-Reference-Drivers) 的 `8180_CLS/200.0.70.0` 目录下载 `qcwlan6800sc8180.cab`（版本 **1.0.1700**），解压到空文件夹（`expand qcwlan6800sc8180.cab -F:* C:\wlan`），然后在管理员命令提示符中运行 `pnputil /add-driver C:\wlan\qcwlan6800sc8180.inf /install`。请使用这个版本：1.0.2000、1.0.2140 和 1.0.2160 曾在这里导致 Windows 崩溃。那是在内存问题修复之前，之后还没有重新测试。
* **可选：使用手机自己的 MAC 地址。** 默认情况下，驱动会生成一个通用地址，而且每次启动都会变化，因此只允许已登记设备的网络可能会拒绝连接。
  1. 在已 root 的 Android 中读取手机地址：`su -c 'xxd -p /data/vendor/mac_addr/wlan.mac'` 会输出它的 12 位十六进制数字。
  2. 在 Windows 中打开设备管理器 > 高通 Wi-Fi 网卡 > 详细信息 > **驱动程序密钥**，其末尾是类似 `\0001` 的编号。
  3. 在 `regedit` 中打开 `HKLM\SYSTEM\CurrentControlSet\Control\Class` 下对应的项，新建名为 `MacAddress` 的字符串值，内容写成 `xx:xx:xx:xx:xx:xx`，然后重启 Windows。删除该值即可恢复。

  驱动的"Network Address"设置（`NetworkAddress`）不适用：它只接受本地管理地址，会直接忽略真实地址，且没有任何提示。
* **可选：使用手机自己的射频参数。** 默认使用通用参数。驱动会优先查找名为 `bdwlan.eff` 的文件，因此无需改动已签名的驱动包。
  1. 在已 root 的 Android 中复制 `/vendor/firmware_mnt/image/qca6390/bd_l11r.elf`。这是测试手机上 Android 加载的文件，其他版本的手机可能使用不同的文件。
  2. 在 Windows 中将其保存为 `C:\Windows\System32\drivers\bdwlan.eff`，然后重启。删除该文件即可恢复。

  驱动日志确认它加载了该文件。一次测试中连接速率没有变化，信号覆盖范围尚未比较。
* 请不要公开这两样东西：地址可以识别你的手机，射频文件属于高通/小米。本仓库不包含它们。
* 已知不足：
  * **Wi-Fi 芯片可以访问手机的全部内存**，因为 SMMU 没有限制它。没有 IOMMU 的电脑也是如此，但这部手机上的 Android 更严格。

完整的调查过程见 [docs/pcie-wifi-experiment.md](docs/pcie-wifi-experiment.md)（英文）。

仍然使用假 PEP 的原因没有变：高通闭源的 `PmicDxe`（取自另一款产品）在 munch 上会触发断言并反复重启，因此保持禁用；按键改由 `MunchButtonsDxe` 直接读取。

调查笔记见 [docs/touch-usb-investigation.md](docs/touch-usb-investigation.md)（英文）。

---

## 🙋 欢迎帮忙

这是一个单人维护、只有一台测试机的项目。到目前为止的每一部分（USB 主机、触摸、时钟、Wi-Fi）都是通过阅读 Linux 设备树，再编写一个小型固件驱动和一个 Windows 驱动实现的。如果你有 POCO F4 / Redmi K40S，即使不会写代码也能帮上忙：

* **试用并反馈。** 提交一份[设备测试报告](https://github.com/0xSelenicDove/edk2-msm-munch/issues/new?template=device-test-report.yml)：手机版本（内存大小、国行/国际版）、使用的构建、哪些能用、哪些不能用。
* **认领任务：** Windows 蓝牙、触摸边缘校准和睡眠/恢复、关机时的 `INTERNAL_POWER_ERROR`、音频。带有 [`help wanted`](https://github.com/0xSelenicDove/edk2-msm-munch/labels/help%20wanted) 标签的 Issue 说明了从哪里入手。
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
