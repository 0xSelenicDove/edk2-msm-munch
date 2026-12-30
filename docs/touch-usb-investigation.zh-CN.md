# 触摸屏与 USB 初始化调查（munch）

[English](touch-usb-investigation.md) | **简体中文**

## 调查结果

1. **早期 `munch` 使用了 `alioth`（POCO F3）的表。**
   - `Platform/Xiaomi/sm8250/FdtBlob_compat/munch.dtb` 和 `alioth.dtb` 的 MD5 相同，型号字符串是 `xiaomi alioth`。
   - `AcpiTables/munch/DSDT.aml` 和 `alioth/DSDT.aml` 的 MD5 相同。
   - 触控芯片、GPIO 和 I2C 分配，以及 USB-C/PD 接线都需要在真正的 munch 上核对。
2. **早期 DSDT 只公开了很少的硬件。** `dsdt_common.asl` 只包含 `ufs.asl` 和 `Pep_lpi.asl`。`usb.asl`、`buses.asl`（QUP I2C/SPI）、`qcgpio.asl`（TLMM）、`spmi.asl`、`pmic_*`、`pep.asl`、`graphics.asl`、`cust_touch.asl`、`cust_arraybutton.asl` 和 `wcnss_bt.asl` 都被注释掉了。禁用这些节点后，Windows 看不到 USB 控制器和触摸屏。
3. **镜像里的 UEFI 已包含 USB 主机栈。** 包括 `XhciPciEmulation`、`XhciDxe`、`UsbConfigDxe`、`UsbPwrCtrlDxe`、`UsbfnDwc3Dxe`，以及 `UsbBusDxe`、`UsbKbDxe`、`UsbMouseDxe`。这些二进制文件来自 `Platform/EFI_Binaries` 子模块，当时的工作树没有检出它，无法检查。UEFI 中的 USB 键盘能否使用，需要和 Windows 下的情况分开测试。
4. `PlatformMemoryMapLib.c` 已映射 `USB30_PRIM`（0x0A600000）、`USB30_SEC`（0x0A800000）、QUPV3 GSI 和 TLMM 区域，因此可以访问这些 MMIO 地址。
5. `munch.fdf.inc` 没有接入 `ButtonsDxe`，alioth 有接入。音量键的行为尚未验证。

## 先做 USB

USB 所需的板级信息较少。先让键盘、鼠标和有线网卡工作，才方便在手机上调试 Windows。触摸屏需要确认具体芯片、I2C/SPI 总线、中断和复位 GPIO、稳压器、固件，以及支持该芯片的 Windows 驱动。

### USB 计划

1. 检出子模块（`git submodule update --init Platform/EFI_Binaries`），确认 SM8250 的 USB 二进制文件存在。
2. 在 `Dsdt.asl` 中加入 `Include("usb.asl")`。当时只有面向 MSM8998 的 [`usb.asl`](https://github.com/0xSelenicDove/edk2-msm-munch/blob/c3be980c05d6b8db7b3a329369aeff95dd4b46b0/Platform/Google/msm8998/AcpiTables/usb.asl)，需要为 SM8250 重写。描述 DWC3 `USB30_PRIM`（基址 `0x0A600000`，大小 `0x11B000`）、对应的 SPI 中断，并限定为主机模式。地址与 IRQ 以设备树或 SM8250 下游的 `kona.dtsi` 为准。
3. 补齐依赖的节点，包括 `qcgpio.asl`、`pep.asl`，以及 VBUS 和 Type-C 角色切换所需的 PMIC/SPMI 部分。另一种做法是告诉 Windows 控制器已由 UEFI 供电。
4. 用 `./build.sh --device munch --acpi` 重新生成 `DSDT.aml`，刷入后用设备管理器（`devmgmt`）查看是否有无法识别或报错的 USB 控制器。用带电源的 OTG 集线器和键盘测试。
5. 如果键盘只在 UEFI 启动菜单可用，问题在 ACPI。如果两边都不可用，检查 `UsbConfigDxe` 和 PMIC 的角色切换。当时闭源 `PmicDxe` 在 `Apriori.fdf.inc` 和 `dxe.fdf.inc` 中禁用，Type-C 端口可能因此没有配置 VBUS 或角色。

### 触摸屏计划

1. 从原厂 Android DTB（手机上的 `/sys/firmware/devicetree`，或从 `boot`、`dtbo` 提取）以及 `dmesg | grep -i touch` 确认 munch 的触控芯片和接线。
2. 从相近设备移植匹配的 `cust_touch.asl` 和 `buses.asl`（QUP I2C 或 SPI）。源码树中的 SDM845 示例（`Platform/LG/sdm845/.../cust_touch.asl`）用的是其他芯片。
3. 确认 Windows 有对应驱动。Goodix、FocalTech、Novatek 的原厂驱动通常没有 ARM64 Windows 版本可用。

## 当时还缺什么

- 仍需一份原厂 munch DTB 来核对 USB、触摸屏和 GPIO 接线，并换掉复制来的 `munch.dtb`。
- 能否用串口/UART 或其他不依赖 USB 的方式调试仍不清楚。否则每改一次 ACPI 就要重刷一次。

## USB 调查结果（分析 `edk2-msm-binary` 的 d097b8a 版本）

这些记录来自 SM8250 USB 二进制文件的 `.depex` 和 `strings` 输出。本节的假设当时还没有在手机上验证。

### UEFI 依赖链

`XhciPciEmulation` → `UsbConfigDxe` → `UsbPwrCtrlDxe` → `PmicDxe` 提供的 PMIC 协议。

- `XhciPciEmulation` 会记录 "Unable to open USB Config Protocol" 和 "Unable to configure USB in host mode"，因此依赖 `UsbConfigDxe`。
- `UsbConfigDxe` 会记录 "Failed to open Power Control USB protocol" 和 "Failed to call PMIC ChargerPort Status"。它的 depex 包含 GUID `b0760469-970c-487a-a4b5-28db7b45cef1`，这个 GUID 也出现在 `PmicDxe` 的二进制文件及 `ChipInfo` 中。
- `PmicDxe` 包含 SCHG 充电器代码（`EFI_PmicSchgGetChargerPortType`、`pm_schg_driver.c`）。USB 配置读取的就是这里的 Type-C 或充电端口状态。
- 提交 `cb9bf8f` 在 `Platform/Qualcomm/sm8250/Apriori.fdf.inc` 和 `dxe.fdf.inc` 中都注释掉了 `PmicDxe`。当时的假设是，去掉它后 `UsbConfigDxe` 不会被调度，UEFI 也就没有 USB 主机功能。尚未确认哪个二进制文件注册了该 GUID。

### 为什么禁用 PmicDxe

提交 `5d54d77`、`b14d952` 和 `cb9bf8f` 都在排查 `ASSERT DebugLib.c +78` 崩溃。先把 DebugLib 换成 `BaseDebugLibNull`，后来移除了 `PmicDxe`。当时推测断言字符串来自高通闭源二进制文件。它自己的 DebugLib 是静态链接的，字符串中还能看到三星的构建路径，因此更换 EDK2 的 DebugLib 不会影响它。崩溃的根因仍不清楚。

### Windows 的 ACPI 部分

Windows 仍需要 DSDT 声明 USB 控制器。对应的 MMIO 范围是 `USB30_PRIM` 0x0A600000 和 `USB30_SEC` 0x0A800000，两者都已在内存映射中。

### 后续实验顺序

1. 重新启用 `PmicDxe` 构建测试镜像，保持 `munch.dtb` 和内存映射原样。看串口或帧缓冲是否报崩溃，再试 USB 键盘能否在 UEFI 菜单中使用，以便分清 UEFI 和 Windows 两侧的问题。
2. 从实际内核设备树提取 SM8250 USB 节点（需要原厂 munch DTB），为主控制器编写只支持主机模式的 `usb.asl`。
3. 在 `munch/Dsdt.asl` 中引入 `usb.asl`，用 `iasl` 重建，再在 Windows 中用带电源的 OTG 集线器测试。
4. 检查手机是否正确报告 Type-C 角色和 VBUS 状态。角色切换失败的现象与 ACPI 节点缺失一样。

### 构建环境

当时这台 Mac 没有安装 `iasl`、`dtc` 和工具链，ACPI 或 DTB 修改需在 CI 或 Linux 机器上构建。

## 启动菜单（SimpleInit）已回退

- `ButtonsDxe`（音量键和电源键）依赖 `PmicGpioProtocol`、`PmicPONProtocol`，两者都来自 `PmicDxe`。禁用 `PmicDxe` 后按键同样不可用，和 USB 的依赖问题一致。
- 当时重新启用了 `PmicDxe`（Apriori 和 dxe），还在 `sm8250.fdf` 中启用了 `SimpleInitMain` 和 `KernelFdtDxe`。Windows 启动项排在 SimpleInit 之后，让菜单先出现。
- “Reboot to Android” 需要安装器 ZIP 构建（`ENABLE_LINUX_UTILS=1`），CI 已产出该构建。
- 记录这一步时，本机没有工具链，既没在本地构建，也没刷机。如果 `PmicDxe` 再次触发旧的 `DebugLib.c +78` 断言，按键和菜单导航都不能用。后续实测出现了循环重启，见下文。

## 从真机读取的 munch 硬件数据（2026-11-17）

来源是原厂 Android 14、内核 4.19.157 的 munch（`22021211RG`，hwc CN）上的 `/sys/firmware/fdt`。`munch.dtb` 已换成这份设备树，型号字符串变为 `xiaomi munch`。当时 DSDT 仍沿用 alioth 的副本。

| 项目 | munch（真机设备树） | alioth（旧副本） |
| :--- | :--- | :--- |
| 触摸屏 | FocalTech `focaltech,fts`，使用 **SPI** `qupv3_se4_spi`（`spi@990000`），复位 GPIO 33，中断 GPIO 39，10 点触控 | FocalTech，使用不同的总线和引脚 |
| USB | `ssusb@a600000`（usb0）和 `ssusb@a800000`（usb1），两者均为 `dr_mode = "drd"`、`qcom,dwc-usb3-msm`，PD PHY 为 `qcom,usb-pdphy@1700` | 控制器相同，板级接线不同 |
| 电量计与充电器 | **外置 TI `bq27z561` 电量计和 `bq2597x` 主从充电器**，另有 `smb1390`，也存在 PM8150B `qcom,qpnp-smb5` 和 `fg-gen4` 节点 | 内置 `fg-gen4`、`bq2597x-standalone` |
| 内存 | 0x80000000，大小 0x39900000；0x200000000，大小 0x180000000；0xC0000000，大小 0x140000000（约 12 GB） | 0x80000000，大小 0x3bb00000；0xC0000000，大小 0x1c0000000（约 8 GB） |

### 对移植的影响

- **触摸屏。** Windows 需要 SPI 总线节点（QUP SE4，0x990000）、GPIO 控制器，以及使用对应引脚的 FocalTech 设备节点。这里走 SPI，源码树里的 I2C 示例用不上。
- **PmicDxe 崩溃的一个假设。** `PmicDxe` 有电量计和电池配置代码（`PmicFgBattProfileTokenPtrArrCallBack`、"Reading Profile Match"）。munch 通过外置 `bq27z561` 读取电池，这可能解释 PMIC 电池路径为何失败，但尚未验证。
- **内存映射。** 当时 `PlatformMemoryMapLib.c` 仍沿用 alioth 的布局，到 8 GB 为止。munch 约有 12 GB，布局也不同，这可能与早期的 MEMORY_MANAGEMENT 蓝屏有关。

### 启动测试（2026-11-17）

- Bootloader 拒绝直接加载 `boot-munch.img`（启动头 v1、页大小 2048 字节）。旧构建用 `fastboot boot` 会报 "Load Error"，刷入后会退回 fastboot。原厂启动镜像用 v3 启动头，页大小为 4096 字节。安装器 ZIP 会修改实际启动镜像，应使用该 ZIP。
- 重新启用 `PmicDxe` 后手机循环重启。屏幕先显示 "…back registration failed, Status = 0x8000000000000003"，随后 `PmicDxe` 报 `ASSERT DebugLib.c +78: Format != ((void *) 0)`。
- 已备份原厂 `boot_a`（未提交到 Git），并恢复 Android。

## USB 主机已可用（2026-11-17）

改完后，USB 鼠标在 Windows 下可以使用。

- 从屏幕读到的 Bootloader 状态是：usb30_prim GDSC 已上电，复位已释放，master、sleep、AXI 和 PHY-aux 时钟已开启。`mock_utmi_clk` 关闭，DWC3 处于设备模式（`CURMOD 0`），`phy_pipe_clk` 关闭。
- 固件 `MunchUsbDxe` 启用 `mock_utmi_clk`（GCC 0xF01C），在 QSCRATCH 的 `GENERAL_CFG` 中选择 UTMI 用作 PIPE，停止设备控制器，再设置 `GCTL.PRTCAPDIR = host`。之后 xHCI 读出 `HCIVERSION 0x0110`。UEFI 的内存映射还需要加入 GCC（0x100000）。
- Windows 侧让 `USB0` 以 `PNP0D10` 使用内置 usbxhci。试过但未采用的方案有：`QCOM25A6` 和 qcxhcifilter8250（无论是否加额外唤醒中断和 IORT 都会触发 CLOCK_WATCHDOG）、依赖 PEP 的 URS/Type-C 路径，以及真实的 PEP0（qcpep 添加设备失败）。
- 第一次卡死发生在控制器仍处于设备模式时。切到主机模式后，高通的过滤驱动又导致了一次卡死。

## USB 鼠标的连接稳定性（2026-11-18）

早期构建里，鼠标有时要在开机后拔插一次。因为 `USB0` 声明了 `_S0W = 3`，即系统运行时可从 D3 唤醒，Windows 空闲时会把 xHCI 切到 D3。但 `_CRS` 没有声明控制器所需的唤醒中断（HS-PHY DP/DM wake、pwr_event）。改成 `_S0W = 0`（只允许 D0）后，鼠标能保持连接，重新拔插后也能正常工作。

## INTERNAL_POWER_ERROR（0xA0）的两个原因（2026-12-28）

调用安全固件的 PSCI 接口失败时，Windows 会报 0xA0，参数为 `0xBEEF, 0x8003, <PSCI function>, <return value>`。第三项可以区分两种崩溃。

**熄屏或待机：`0xC4000001`（CPU_SUSPEND），`0xFFFFFFFE`（INVALID_PARAMETERS）。**

- 保存的 7 份转储都在栈上记录了被拒绝的电源状态 `0x4100B344`。它是 `_LPI` 各项的和：C4 `0x40000004` + D4 `0x40` + DRIPS `0xB300` + level `0x01000000`。
- 这是主线 Linux 中 SC7280/SM7325 使用的值，`Pep_lpi.asl` 源于那里。SM8250 在主线使用 `0x4100C244`，手机设备树的值为 `0xC24`。
- `System.evtx` 中 10 次 0xA0 重启都有 `ConnectedStandbyInProgress = 1`，0x101、0x7E 和 0x50 的重启都没有这一项。两份亮屏时抓取的内核转储显示系统此前从未进入平台电源状态，因此崩溃发生在待机时第一次尝试进入该状态。
- 在 munch 的 `Pep_lpi.asl` 里禁用了 D4 和 DRIPS。各核心仍可分别休眠，但待机比真正的深度睡眠更耗电。2026-12-28 用构建 `f96d1cd` 在真机上测试了两次，分别待机 6 分 25 秒和 19 分 36 秒，均正常退出（Kernel-Power 506 后出现 507），没有崩溃。未测待机耗电。
- 触摸屏不能唤醒手机。USB 鼠标可以，从 `315b401` 起电源键也可以。
- 2026-12-28 在真机测试电源键，短按进入睡眠，再按一次唤醒。`power_button.asl` 在未安装高通 PMIC 驱动的情况下添加电源键。Windows 内置的 Generic Event Device（`ACPI0013`）接收 PMIC 中断（GSIV 0x201），然后通知标准 `PNP0C0C` 按键。`acpiexec` 下的模拟 PMIC 测试也通过了。当时还没测长时间待机后用电源键唤醒。
- 未尝试使用 `0xC200`。它应该会被接受，但 SoC 会真正断电，现有配置还没有建立唤醒路径。
- 仓库中的其他 SM8250 设备也使用同一张表。

**关机、重启或休眠：`0x84000013`（MEM_PROTECT），`0xFFFFFFFF`（NOT_SUPPORTED）。问题仍未解决。**

- 数值从屏幕读取，没有对应的转储。内核代码和现象相符：Windows 在启动时查询 PSCI_FEATURES，安全固件报告支持 MEM_PROTECT，于是 Windows 在关机的最后一步调用它，并把任何错误当作致命错误。
- 这解释了先禁用 C3、再同时禁用 C3 和 C4 为什么都没用。返回状态来自高通签名的安全固件，尚无已知的 ACPI 修复。文件系统保持干净。
- 在 UEFI 中实测（2026-12-30）：通过 SMC 调用的 PSCI 1.1 报告支持 MEM_PROTECT，但 `MEM_PROTECT(0)` 返回 -1。改用 HVC 时，第一个 PSCI 调用就会让手机卡死，所以不要设置 FADT 的 ARM 启动标志中的 HVC 位。
- 休眠以前会更早崩溃，报 `CLOCK_WATCHDOG_TIMEOUT`（0x101）：固件没有 FACS 表，Windows 因此读取物理地址 0。`Facs.dsl` 修复了这个问题。2026-12-29 的转储显示，写入休眠镜像的步骤报告成功后，休眠会走到同一个 MEM_PROTECT 调用。恢复会话还需要 SMBIOS 表，请参阅[休眠记录](hibernation-investigation.zh-CN.md#恢复会话使用重启设置时可用)。

## 触摸屏固件初调（`feat/munch-touch` 分支，当时未合并）

**结果（2026-11-18/19）。** `MunchTouchDxe` 从固件侧读出了 FocalTech 芯片 ID：`Touch chip ID: 56 52 (expect 56 52)`。SPI 总线、电源轨和帧格式（4 字节头、3 个空字节、CRC16-kermit）都已验证。Windows 仍需要 FocalTech SPI 触控驱动，当时的镜像内没有。

以下现象按发现顺序记录，均来自拍摄的启动画面。

1. **`s_ahb` 时钟本身没坏。** `gcc_qupv3_wrap_0_s_ahb_clk`（`0x17008`）支持硬件时钟门控（bit 1）。启用门控后，分支空闲时状态 bit 31 显示关闭，Linux 在这一模式下会跳过 halt 检查（`clk_branch_in_hwcg_mode`）。清掉 bit 1 后，状态显示已开启（`0x00000000`），SE4 可访问（`fw 00000101`，proto 1 为 SPI，FIFO 接口开启）。最初怀疑这个时钟需要 RPMh 总线投票，实测并非如此。
2. **不能通过 SPMI 开关触控电源轨。** pm8150l LDO 在 SPMI SID 5 上。SID 4 没有 PID `0x40-0x4F`。APID 表给出的各 SID APID 数是 `70 51 106 24 63 53 125 0`，仲裁器版本为 `ver 50010000`，PID `0x540-0x54A` 归 EE 4 所有。触控电源轨由 RPMh 控制，因此在固件中实现了 RPMh 客户端。
3. **固件发出的 RPMh 请求有效。**
   - cmd-db 位于 `0x80860000`。偏移 +4 的魔数是 `db 30 03 0c`，从 +8 起有 8 个资源头，每个 16 字节。数据从 `0x90` 开始，条目为 24 字节（`id[8]`、`prio[2]`、`addr`、`len`、`offset`）。`ldoc1` = `0x42D00`，`ldoc10` = `0x41200`（`ldoc10` +4 是使能）。
   - APPS RSC DRV2 位于 `0x18220000`，ID 为 `0x00020000`（v2.x 寄存器布局），子配置是 `0x800C8104`（DRV2 有 8 个 TCS）。TCS 基址为 `0x18220000 + 0xD00`，步长 672 字节。Bootloader 留下的 TCS0 正忙（cmd_enable 1、control `0x01010000`），所以使用空闲的 TCS1（control `0x00010000`）。
   - VRM 请求在 `addr+0` 写入以 mV 为单位的电压，在 `addr+4` 写入使能值 `1`，msgid 为 `8 | RESP_REQ | WRITE`。通过 CONTROL 先使能 AMC 再触发，命令状态 bit 16 表示完成（`0x00010101`）。RSC IRQ 状态位在这里不可靠，应轮询命令状态。`ldoc1` 请求 1800 mV，`ldoc10` 请求 3200 mV。通过 SPMI 只读检查 LDO 寄存器，读到 `vset 0708` 和 `0CF0`，使能位为 `0x80`。
   - QUP 不需要 BCM 投票（QUP0/CN0）。驱动仍有这段备用代码，但没有用上。
4. **SPI 操作码。** 全双工对应 GENI 操作码 3（`TX_ONLY | RX_ONLY`）。操作码 7 是先 TX 后 RX，发完所有字节才给接收端时钟，导致 RX 字节全一样（`0D 0D ...`），回环也全是零。改用操作码 3 后，SE 回环返回 `A5 3C 0F F0`，芯片也能应答。
5. SPI 模式 0 可用，频率为 19.2 MHz / 4。根据真机设备树和 `pinctrl-sm8250.c`，GPIO 8-11 使用功能 1（`qup4`）。电源轨开启 300 ms 后释放 GPIO 33 复位，随后中断引脚（GPIO 39）读到 1。

当时的待办：

- 测试驱动会打印状态并把启动画面停留 20 秒，不能原样合入 master。下一步是在 Windows 侧添加 ACPI SPI 节点和 FocalTech 驱动。触控电源轨由固件供电，或者由 Windows 自己通过 RPMh 路径（PEP）控制。
- 请求 3200 mV 后，`L10` 读回 `vset 0CF0`（3.28 V）。可能是 PMIC 档位取整，未继续调查。

## Windows 触控驱动的可行性与方案（2026-11-19）

以下是编写 Windows 驱动前已知的条件。

- 手头的 BCD 已启用测试签名（`AllowPrereleaseSignatures` `16000049` = 1，`DisableIntegrityChecks` `16000048` = 1），因此能加载测试签名驱动。
- PEP0 是占位的 `PNP0D80`。高通 SPI/GPIO 栈（`qcspi8250` `QCOM250F`、`qcgpio8250` `QCOM250D`）无法由它取得时钟、引脚或供电配置，不能作为可靠的基础。芯片使用带 CRC 的 FTS 寄存器协议，不支持 HID-over-SPI，因此内置 `hidspi_km`（`PNP0C51`）也不适用。
- 固件已完成硬件配置，Windows 没有驱动接管，因此不会撤销这些设置。QUP 时钟投票（`GCC+0x52008`）已发出，s_ahb 硬件门控关闭，GPIO 8-11 已切到 SE4，两路 RPMh LDO 已投票，复位已释放，SE4 GENI 已初始化（SPI 模式 0、8 bit、4.8 MHz）。Windows 驱动只需完成寄存器级 SPI 传输并解码触控帧。
- 厂商的 `focaltech_core.c` 给出了触控帧格式。读寄存器 `0x01`（命令字节 `0xA0` 表示读加 CRC，另有 2 个长度字节、3 个空字节），取 63 字节数据。字节 2 的低半字节是触点数，每个触点占 6 字节：`[3]` 的 bit 7:6 是事件（0 按下、1 抬起、2 接触），`[3]` 的低半字节和 `[4]` 是 X 高位，`[5]` 的高半字节是 ID，低半字节和 `[6]` 是 Y，`[7]` 和 `[8]` 是精度和面积。X = `((b3 & 0x0F) << 11) + (b4 << 3) + ((b7 & 0xE0) >> 5)`，Y 同理，使用 `b5`、`b6` 和 `(b7 & 0x1C) >> 2`。ID 大于等于 10 表示没有触点。按 DT 的 `display-coords`（`0x2a30`、`0x5dc0`），当时估计坐标范围为 0..10800 x 0..24000，支持 10 点。INT 引脚（GPIO 39，低电平有效）通知新帧。
- 一帧连同帧头共 72 字节，超过 SE FIFO 的 16 字（64 字节）。驱动需要在传输期间补充 TX、排空 RX，或者减少读取的触点数。

当时提出的方案：

1. **固件（`MunchTouchDxe`）。** 保留初始化和 RPMh VRM 投票，去掉屏幕文字和 20 秒暂停。向 munch DSDT 添加 ACPI 设备 `MFTS0001`，描述 SE4（`0x990000`、`0x4000`）和 GPIO 39 所在的南侧 TLMM 页（`0x0F527000`、`0x1000`，电平在 +4 的 `io` 寄存器中）。
2. **Windows 驱动（KMDF，`munchfts.sys`）。** 映射两段资源，每约 8 ms 轮询 GPIO 39（用中断则需要高通 GPIO 驱动）。用 GENI 操作码 3 全双工传输并补充 FIFO，检查 CRC、解码，通过 VHF（Virtual HID Framework）上报 10 点 HID 触控数据。用 GitHub Actions 的 Windows runner 和 WDK 构建 ARM64 版本，测试签名后通过 `pnputil` 安装。手机上需要能执行命令，可用此前的启动文件夹脚本，或在 USB 主机可用后通过 USB 网卡和 RDP 操作。
3. 风险包括没有真正的 PEP 时 Windows 的电源管理（设备留在 D0，暂时可用）、睡眠后电源轨和时钟投票能否保持（未测试），以及首次安装驱动时需要可用的输入设备（USB 鼠标已可用）。

## Windows 下触摸屏可用（2026-11-19）

在 `feat/munch-touch` 上用 `munchfts.sys` 测试，Windows 触控可用。测试时该分支尚未合并。

- **固件 `MunchTouchDxe`。** 静默模式下 `MUNCH_TOUCH_VERBOSE` = FALSE，负责时钟、引脚、RPMh 电源轨、复位和 SE4 初始化。只输出一行 `MunchTouch: chip ID 56 52`，停留 1 秒。
- **ACPI `AcpiTables/munch/touch_fts.asl`。** 设备 `MFTS0001` 描述 SE4（`0x990000`、`0x4000`）及 GPIO 39 所在的南侧 TLMM 页（`0xF527000`、`0x1000`）。`DSDT.aml` 是提交到仓库的产物，CI 不会自动重编。修改 `.asl` 后必须运行 `build-dsdt.yml` 并提交新生成的 `DSDT.aml`，否则 Windows 看不到设备。这曾多花了一轮测试。
- **驱动 `windows/munchfts/`（KMDF + VHF）。** 映射两段资源，用和固件一样的序列重新初始化 GENI SPI（全双工操作码 3）。系统线程每 8 ms 轮询一次 FTS 触控寄存器 `0x01`（定时器分辨率 1 ms），解码最多 10 个触点，通过 VHF 提交 HID 报告。日志位于 `C:\Windows\Temp\munchfts.log`。
- **调试记录。**
  - KMDF 驱动使用 VHF 时，INF 的 `.HW` 节需要 `HKR,,"LowerFilters",0x00010000,"vhf"`。否则 `VhfCreate` 返回 `STATUS_NOT_SUPPORTED`（`0xC00000BB`）。
  - WDF 高精度定时器回调在 PASSIVE_LEVEL 没得到可用日志。改用系统线程和 `KeDelayExecutionThread` 后正常。
  - 在设备运行期间更新驱动会留下 `CM_PROB_NEED_RESTART`，重启后才会加载新版。
  - 测试环境为 Windows 11 24H2（build 26100）ARM64，开启测试签名。CI（`build-munchfts.yml`，windows-2022 和 NuGet WDK 10.0.26100.6584）构建、测试签名并生成目录文件。`munchfts-test.cer` 需要加入 Root 和 TrustedPublisher 证书存储。
  - 当时手机上没有可用的 shell，安装时从 Android 对 Windows 分区（`/dev/block/sda36`，每次强制重启后都处于 dirty 状态）先执行 `fsck.ntfs -d`，再执行 `mount.ntfs -o rw`。把驱动包复制到 `C:\munchfts`，再放入启动脚本（`...\Users\<user>\AppData\Roaming\Microsoft\Windows\Start Menu\Programs\Startup\munchfts-startup.cmd`）。如果没有 `C:\munchfts\done.txt`，脚本会以管理员权限重新启动 `install.cmd`，出现 UAC 提示时用鼠标点“是”。删除 `done.txt` 可以再次运行。这是当时的测试记录，[PCIe/Wi-Fi 调查](pcie-wifi-experiment.zh-CN.md)记录了反复清除 NTFS 日志带来的损坏。
- **尚未解决。** 系统线程以 125 Hz 一直轮询，还没有处理中断、D 状态或睡眠。未验证 Windows 睡眠时的供电和时钟。屏幕上的固件日志和测试证书安装仍是测试方案，当时没有合入 master。

### 校准（2026-11-19）

- 芯片以 1/8 像素为单位报告坐标。1080x2400 面板的范围约为 0..8639 x 0..19199。从 DT 的 `display-coords` 得出的最初估计值 10800 x 24000 不对，离左上角越远，触点偏差越大。HID 描述符已改用 8639 x 19199。
- 空闲帧全部是 `0xFF`，触点数为 `0x0F`。驱动将其视为无接触，并结束尚未抬起的触点。
- 芯片不报告最外侧的一条区域。观察到最小 X 约 41、最小 Y 约 195-228（距边缘约 5 px 和 25-28 px），最大 X 约 8290、最大 Y 约 19110。`MapAxis()` 只拉伸外沿范围（左右约 100 px，上下约 200 px），中央区域不变，使角落可以点到。左上角的回收站等位置仍比别处难点。
- 边缘滤波寄存器 `0x9c` 的厂商默认值是 2。写成 0 后读回也是 0，但上方两个角没变得更好点，所以保留默认值，驱动只记录它。
- 在关闭完整性检查的测试环境里，曾直接替换所有 `Windows\System32\DriverStore\FileRepository\munchfts.inf_arm64_*` 目录里的 `munchfts.sys`，然后正常重启。这个测试没有重新安装驱动或触发 UAC。
