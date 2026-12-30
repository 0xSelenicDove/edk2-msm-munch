# NFC 调查（munch）

[English](fingerprint-nfc-investigation.md) | **简体中文**

2026-12-28 的源码审阅记录。NFC 硬件和拟议的驱动方案仍需在手机上验证。

## NFC

### 已知信息

munch 包含 [`xiaomi-sm8250-common.dtsi`](https://github.com/LineageOS/android_kernel_xiaomi_sm8250/blob/lineage-24.0/arch/arm64/boot/dts/vendor/qcom/xiaomi-sm8250-common.dtsi)。该文件记录了 NFC 接线。

| 信号 | 接线 |
| :--- | :--- |
| 总线 | I2C，QUP wrapper 0，串行引擎 1（`0x984000`），最高 1 MHz |
| 地址 | `0x28` |
| SDA / SCL | GPIO 4 / 5，功能 `qup1` |
| 中断 | GPIO 111 |
| 使能（VEN） | GPIO 83 |
| 固件下载 | GPIO 110（保持低电平） |
| 时钟请求 | GPIO 7 |

设备树列出了使用 NCI 协议的 NXP 控制器（`qcom,nq-nci`）。Android 驱动会在启动时读取具体型号，这份记录里还没有型号信息。

Android 内核直接驱动这条总线，因此读取标签应该不需要安全世界组件。LineageOS 为 munch 的三个版本都标注了 NFC 支持，包括印度版。

测试机上的 Windows 已注册 `NfcCx0102`。微软的 NFC 类扩展负责处理 NCI、标签类型和 Windows NFC 接口。设备驱动负责在扩展和控制器之间传递 NCI 数据包。微软提供了[示例驱动](https://github.com/microsoft/Windows-driver-samples/tree/main/nfc/NfcCxSample)。

触摸屏使用同一个 QUP wrapper 上的串行引擎 4。编写 NFC 驱动时可以参考 `MunchTouchDxe` 和 `munchfts` 的时钟配置及寄存器访问代码。

### 计划

1. 固件探测驱动（`MunchNfcDxe`）启用串行引擎 1 的时钟、配置引脚并给 VEN 一个脉冲。随后发送 NCI `CORE_RESET`（`20 00 01 00`，保留配置）和 `CORE_INIT`，将应答记录到 ESP 上的 `\munch-nfc.log`。**已完成，芯片有应答（2026-12-29）。** 芯片使用 NCI 2.0，两条命令均返回状态 0。复位通知为 `60 00 0A 02 00 20 04 05 01 A4 01 10 60`（厂商 4，即 NXP；固件 01.10.60）。请保留引擎的硬件频率切换（DFS）：最初的版本关闭了 DFS，却没有强制开启时钟，结果卡在第一条 I2C 命令上。目前还没有尝试读取标签。
2. 添加 ACPI 设备节点，描述串行引擎寄存器和 GPIO 所在的页。
3. 编写 NfcCx 的 UMDF 2 客户端。此移植没有 Windows I2C 或 GPIO 驱动，客户端需要直接访问硬件以映射寄存器，或者借助一个小型内核辅助驱动。可以先像 `munchfts` 一样轮询中断引脚。

### 待确认

- Bootloader 是否会把 I2C 固件加载到串行引擎 1，以及普通世界能否访问该引擎。
- 没有 Android 时，芯片能否得到供电和参考时钟。设备树没有为它列出稳压器。
- 睡眠与恢复行为。
- 非接触式支付需要安全元件和钱包支持。本次调查只覆盖 NFC 标签。

## 指纹识别

另见[英文指纹识别调查](fingerprint-investigation.md)和[简体中文版本](fingerprint-investigation.zh-CN.md)。
