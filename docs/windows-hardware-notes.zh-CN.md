# Windows 硬件技术说明

[English](windows-hardware-notes.md) | **简体中文**

[硬件支持状态](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/硬件支持状态)

## USB 主机模式是如何实现的

刚刷完机时鼠标能用，重启后就失灵，Windows 日志里报 *port reset failed*。Bootloader 只在 fastboot 模式下初始化 USB 2.0 PHY。正常启动时，控制器仍然通电，大部分时钟也还在运行，但控制器处于设备模式，`mock_utmi_clk` 处于关闭状态。高通的 `UsbConfigDxe` 一直在等一个本移植没有提供的协议。

每次启动时，`MunchUsbDxe` 都会用 munch 设备树里的调校值执行 Linux 的 Synopsys-femto PHY 初始化。接着启用 UTMI 时钟，把 PIPE 时钟切到 UTMI，停止设备控制器，再切换到主机模式。这里的时钟切换沿用了 Linux 的 `dwc3_qcom_select_utmi_clk`。手机接口只有 USB 2.0，用不到 USB 3.0 PHY。要看驱动的状态日志，请使用关闭 `MUNCH_QUIET_BOOT` 的固件构建。

DSDT 把 `USB0` 声明为标准 ACPI xHCI 控制器（`PNP0D10`）。高通的 `qcxhcifilter`（`QCOM25A6`）曾让 Windows 卡死并报 `CLOCK_WATCHDOG_TIMEOUT`。目前 USB-C 只能做主机。Windows 的 Type-C 端口管理器和 URS 角色切换都依赖高通 PEP，缺少完整的 SM8250 时钟和电源表时，`QCOM2519` 会报 `CM_PROB_FAILED_ADD`。

目前仍使用占位 PEP。来自另一款高通产品的闭源 `PmicDxe` 在 munch 上会触发断言，导致手机反复重启。按键由 `MunchButtonsDxe` 直接读取。排查过程见 [USB 和触摸屏调查笔记](touch-usb-investigation.zh-CN.md)（[英文原文](touch-usb-investigation.md)）。

## USB-C 供电与充电

`MunchOtgDxe` 启用 PM8150B 的 OTG 升压。在 Windows 中，`battery.asl` 会在插入 USB 设备时开启升压，在插入充电器或接口空置时关闭升压。扩展坞先接手机、后接电源时不会给手机充电。请先给扩展坞接电源，再连接手机，或在接通电源后重新连接。

Windows 通过标准 ACPI 电池和充电器接口读取 I2C 电量计。读数可能比 Android 平滑后的电量低几个百分点。充电图标随充电器中断更新。67 W 快充需要小米的电荷泵软件。

<a id="touchscreen-munchfts"></a>
## 触摸屏（`munchfts`）

这台手机没有可用的 PEP，Windows 用不了高通的 SPI 和 GPIO 驱动。硬件初始化由 `MunchTouchDxe` 在 Windows 启动前完成。它打开 QUP 时钟，把 GPIO 8–11 切换为 SPI 功能。`s_ahb` 带有硬件时钟门控，读到的状态有时看起来像时钟没开。

触摸屏的两路电源由 PM8150L 提供，分别是 `ldoc1`（1.8 V）和 `ldoc10`（3.2 V）。这两路电源归 RPMh 管，不能通过 SPMI 开关。固件从 AOP command DB 取地址，再通过 APPS RSC DRV2 发送 RPMh 请求。随后释放 GPIO 33 上的复位信号，把 GENI 串行引擎设为 SPI 模式 0 和全双工操作码 3，最后等待 1 秒。默认只记录错误。需要完整日志时，在 `MunchTouchDxe.c` 里设置 `MUNCH_TOUCH_VERBOSE`。

`touch_fts.asl` 定义了 ACPI 设备 `MFTS0001`，并公开 SE4 寄存器和 GPIO 39 所在的页。改过任何 `.asl` 文件后，运行 *Build munch DSDT.aml*，再把生成的 `DSDT.aml` 提交到仓库。

`windows/munchfts` 里的 KMDF 驱动直接访问 SE4，每 8 ms 读取一次 FTS 触摸帧，再通过 Virtual HID Framework 上报最多 10 个触点。原始坐标以 1/8 像素为单位（0..8639 × 0..19199）。睡眠唤醒后触摸可正常使用，不过驱动目前靠轮询，没有处理中断，也没有专门的睡眠唤醒处理。芯片也不会上报屏幕最上沿一条窄区域内的触摸。

*Build munchfts* 工作流用 NuGet 提供的 WDK 构建 ARM64 驱动并做测试签名。产物包括 `munchfts.sys`、`munchfts.inf`、`munchfts.cat` 和自签名证书 `munchfts-test.cer`。

1. 按 [BCD 配置](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/安装指南#bcd-配置)启用测试签名。
2. 从最新版本下载 [`munchfts-arm64.zip`](https://github.com/0xSelenicDove/edk2-msm-munch/releases/latest/download/munchfts-arm64.zip) 并解压。
3. 将 `munchfts-test.cer` 导入「受信任的根证书颁发机构」和「受信任的发布者」。
4. 在管理员命令提示符中进入解压后的文件夹，运行 `pnputil /add-driver munchfts.inf /install`，然后重启。INF 会把 `vhf` 加为下层筛选驱动。

驱动日志在 `C:\Windows\Temp\munchfts.log`。

<a id="wifi"></a>
## Wi-Fi（QCA6390）

实测从长时间睡眠中唤醒后，Wi-Fi 还能重新连接。持续使用的表现还没验证。

Windows 启动前，`MunchPcieDxe` 通过 RPMh 给 QCA6390 供电，并初始化 PCIe 根复合体 0。Hypervisor 不允许直接旁路 SMMU，所以芯片走一个不做地址转换的 context bank。手机的大部分内存在 4 GB 以上。用 32 位 context bank 时，Windows 驱动会报代码 10。当前能用的配置采用 64 位地址。在这套配置下，Wi-Fi 芯片能访问手机的全部内存。Android 在同一台手机上限制了这类访问。固件日志写到 ESP 上的 `\munch-pcie.log`。

`pcie.asl` 和 `Mcfg.dsl` 向 Windows 描述 PCIe 根复合体。Windows 会把芯片识别为 `PCI\VEN_17CB&DEV_1101`。

### 安装高通驱动

1. 在 [WOA-Project/Qualcomm-Reference-Drivers](https://github.com/WOA-Project/Qualcomm-Reference-Drivers) 的 `8180_CLS/200.0.70.0` 目录下载 `qcwlan6800sc8180.cab`（**1.0.1700**）。
2. 用 `expand qcwlan6800sc8180.cab -F:* C:\wlan` 把文件解压到空目录。
3. 在管理员命令提示符中运行 `pnputil /add-driver C:\wlan\qcwlan6800sc8180.inf /install`。

1.0.2000、1.0.2140 和 1.0.2160 在内存问题修复前都曾导致 Windows 崩溃，修复后还没重新测试这些版本。

### 使用手机原有的 MAC 地址（可选）

驱动每次启动都会生成一个通用 MAC 地址。只允许已登记设备接入的网络可能因此拒绝连接。

1. 在已 root 的 Android 中运行 `su -c 'xxd -p /data/vendor/mac_addr/wlan.mac'`，读取手机 MAC 地址的 12 位十六进制数字。
2. 在 Windows 设备管理器中打开高通 Wi-Fi 网卡，选择「详细信息 → 驱动程序密钥」。末尾一般是 `\0001` 这样的编号。
3. 在 `regedit` 中打开 `HKLM\SYSTEM\CurrentControlSet\Control\Class` 下对应的项，新建字符串值 `MacAddress`，填入 `xx:xx:xx:xx:xx:xx` 格式的地址，然后重启。删除这个值即可撤销修改。

驱动的「Network Address」（`NetworkAddress`）只接受本地管理地址，会直接忽略出厂 MAC 地址，也不会提示。MAC 地址可以识别你的手机，请勿公开。

### 使用手机原有的射频参数（可选）

驱动默认用通用板级数据。如果找到 `bdwlan.eff`，就会先读这个文件，已签名的驱动包无需修改。

1. 在已 root 的 Android 中复制 `/vendor/firmware_mnt/image/qca6390/bd_l11r.elf`。这是测试机实际加载的文件，其他版本的手机可能用的是另一个文件。
2. 在 Windows 中把文件保存为 `C:\Windows\System32\drivers\bdwlan.eff`，然后重启。删除文件即可撤销修改。

驱动日志确认文件已加载。一次测试中连接速率没有变化，信号覆盖范围还没比较过。射频文件属于高通和小米，仓库里没有收录，请勿公开。

初始化日志和早期测试结果见 [PCIe/Wi-Fi 调查笔记](pcie-wifi-experiment.zh-CN.md)（[英文原文](pcie-wifi-experiment.md)）。

<a id="bluetooth-qca6390"></a>
## 蓝牙（QCA6390）

蓝牙已在测试机的 Windows 中可用（2026-12-29）：可以配对，可以一边联网播放音乐一边用蓝牙耳机收听，可以使用蓝牙鼠标，也可以用另一台设备上的通行密钥登录。重启和睡眠后，蓝牙都能恢复。可以同时连接两副耳机；第二副连接时，声音输出设备会消失几秒。

耳机麦克风不可用。对于接在 UART 上的蓝牙，Windows 要求通话音频绕过蓝牙驱动，直接送到音频硬件。高通驱动通过 SLIMbus 把它送到音频处理器，而这台手机的音频处理器在 Windows 中没有可用的驱动。播放音乐不受影响。

仓库里只有 Windows 所需的一部分。其余文件属于高通，不能在这里发布，因此没有现成的安装包。你可以自己准备这些文件，再用脚本在自己的电脑上生成安装包。

| 部分 | 来源 |
| :--- | :--- |
| 供电、时钟和引脚 | 固件：`MunchBtDxe` |
| 串口驱动 | 本仓库的 `windows/munchuart` |
| 为 QCA6390 打过补丁的蓝牙驱动 `qcbtfmuart8250.sys` | 未收录。`windows/munchbt` 可为原版驱动打补丁 |
| 芯片固件：一个补丁文件和一个参数文件（NVM） | 未收录。Android 的蓝牙分区中有这两个文件：`htbtfw20.tlv` 和 `htnv20.bin` |

缺少这些文件时，Windows 会把芯片显示为未知设备，不影响其他功能。

芯片的蓝牙部分接在 UART 上：QUP wrapper 0 的串行引擎 6，GPIO 16–19。高通自己的 UART 驱动依赖可用的 PEP。每次启动时，`MunchBtDxe` 会打开时钟、测试串行引擎、给芯片供电并拉高 GPIO 21 上的 `BT_EN`，然后发送 HCI Reset 和版本查询，把结果写到 ESP 上的 `\munch-bt.log`。芯片有应答时会保持通电，供 Windows 使用。

`munchuart` 是基于 Windows 串口框架（SerCx2）的 KMDF 驱动，对应 `bluetooth.asl` 中的 `ACPI\MUAR0001`。芯片以 115200 波特率启动，随后高通驱动把速率切换到 3 Mbaud。这个串口驱动无法生成高通 INF 默认的 3.2 Mbaud。波特率、数据量、溢出（数据丢失）和线路错误会记录在 `C:\Windows\Temp\munchuart.log` 中。*Build munchuart and munchbtprobe* 工作流负责构建并做测试签名。`munchbtprobe` 是一个测试程序，在 Windows 中发送同样的两条命令。它只对应 `ACPI\MUBT0001`，使用前需要修改 `bluetooth.asl` 中 `BTH0` 的 `_HID`，并重新构建 `DSDT.aml`。

驱动中需要修改的位置和相关设置来自 [elish 项目](https://github.com/dtpmilke/elish)，该项目已在小米平板 5 Pro 上让同款芯片正常工作。

### 生成并安装蓝牙驱动

需要 v1.1.0 或更高版本的固件、已启用的[测试签名](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/安装指南#bcd-配置)、已 root 的 Android，以及一台装有 Python 3.9 或更高版本的电脑。

1. 下载高通原版驱动 [`qcbtfmuart8250.sys`](https://github.com/WOA-Project/windows_silicon_qcom_kona/blob/22221a09e02cb7054792427af60299b1c34d3c3e/Drivers/Bluetooth/BTFMUART/qcbtfmuart8250.sys)。脚本只接受这个版本。请保存到本仓库副本的 `windows/munchbt` 中，Git 会忽略该目录下的高通文件。
2. 在已 root 的 Android 中复制 `/vendor/bt_firmware/image/htbtfw20.tlv` 和 `/vendor/bt_firmware/image/htnv20.bin`，放到同一目录。
3. 在 `windows/munchbt` 中打开终端，安装唯一的依赖，然后生成安装包。遇到无法识别的文件时，脚本会停止。

   ```
   python -m pip install -r requirements.txt
   python build_package.py --driver qcbtfmuart8250.sys --patch htbtfw20.tlv --settings htnv20.bin
   ```

4. 把生成的 `package` 文件夹复制到手机的 Windows 中，例如 `C:\munchbt`。再从最新版本下载 [`munchuart-arm64.zip`](https://github.com/0xSelenicDove/edk2-msm-munch/releases/latest/download/munchuart-arm64.zip)，把其中的文件解压到 `C:\munchuart`。
5. 在管理员命令提示符中信任两个测试证书并安装驱动，先装串口驱动：

   ```
   certutil -addstore Root C:\munchuart\munchuart-test.cer
   certutil -addstore TrustedPublisher C:\munchuart\munchuart-test.cer
   pnputil /add-driver C:\munchuart\munchuart.inf /install
   certutil -addstore Root C:\munchbt\munchbt-test.cer
   certutil -addstore TrustedPublisher C:\munchbt\munchbt-test.cer
   pnputil /add-driver C:\munchbt\munchbt.inf /install
   ```

6. 重启 Windows。

脚本每次都会生成新的证书，不会保存私钥。安装包中含有高通的文件，请勿分享。如需撤销，先用 `pnputil /enum-drivers` 找到对应的两个 `oem*.inf`，分别运行 `pnputil /delete-driver oemNN.inf /uninstall`，然后重启。最后用 `certutil -delstore Root "munchbt test"` 和 `certutil -delstore TrustedPublisher "munchbt test"` 删除证书，并对 `"munchuart test"` 执行同样的操作。

## 使用电池时的睡眠

使用电池时，手机睡眠约 45 分钟后可能会自行关机。目前的睡眠只是浅度待机，每小时约耗电 7.5%。Windows 允许的上限是 5%，超出后就会休眠。接着充电器时不会出现这种情况。

使用预发布版本 `20261230-6e3bc7d` 或更新的固件，并关闭崩溃转储后，重新开机会恢复打开的内容（[关闭方法](hibernation-investigation.zh-CN.md#恢复会话可用)）。目前只用 `shutdown /h` 测试过，尚未测试 Windows 自行休眠。使用较旧的固件时，打开的内容会丢失。

要让手机继续睡眠而不进入休眠，请在管理员命令提示符中运行：

```
powercfg /setdcvalueindex scheme_current sub_presence standbybudgetpercent 100
powercfg /setdcvalueindex scheme_current sub_presence standbyreservetime 0
powercfg /setactive scheme_current
```

修改后，测试机在睡眠中没有再关机（2026-12-29）。睡眠时仍会继续耗电；电量即将耗尽时，Windows 仍可能休眠。如需撤销，把两个值改回 5 和 1200，再运行最后一条命令。
