# NFC 调查（munch）

[English](fingerprint-nfc-investigation.md) | **简体中文**

2026-12-28 的源码审阅记录，并已补充 2026-12-29 的真机测试结果。安装 `munchnfc` 驱动后，NFC 在 Windows 中可用：FIDO2 安全密钥可以通过 NFC 注册和登录；用手机触碰蓝牙耳机上的 NFC 标签时，Windows 会提示设置耳机。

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

设备树列出了使用 NCI 协议的 NXP 控制器（`qcom,nq-nci`）。测试机上的 Android 报告芯片 ID 为 `0xa4`，即 NXP SN100。

Android 内核直接驱动这条总线，因此读取标签应该不需要安全世界组件。LineageOS 为 munch 的三个版本都标注了 NFC 支持，包括印度版。

测试机上的 Windows 已注册 `NfcCx0102`。微软的 NFC 类扩展负责处理 NCI、标签类型和 Windows NFC 接口。设备驱动负责在扩展和控制器之间传递 NCI 数据包。微软提供了[示例驱动](https://github.com/microsoft/Windows-driver-samples/tree/main/nfc/NfcCxSample)。

触摸屏使用同一个 QUP wrapper 上的串行引擎 4。编写 NFC 驱动时可以参考 `MunchTouchDxe` 和 `munchfts` 的时钟配置及寄存器访问代码。

### 计划

1. 固件探测驱动（`MunchNfcDxe`）启用串行引擎 1 的时钟、配置引脚并给 VEN 一个脉冲。随后发送 NCI `CORE_RESET`（`20 00 01 00`，保留配置）和 `CORE_INIT`，将应答记录到 ESP 上的 `\munch-nfc.log`。**已完成，芯片有应答（2026-12-29）。** 芯片使用 NCI 2.0，两条命令均返回状态 0。复位通知为 `60 00 0A 02 00 20 04 05 01 A4 01 10 60`（厂商 4，即 NXP；固件 01.10.60）。请保留引擎的硬件频率切换（DFS）：最初的版本关闭了 DFS，却没有强制开启时钟，结果卡在第一条 I2C 命令上。
2. ACPI 设备（`MNFC0001`，`nfc.asl`）向 Windows 提供串行引擎寄存器以及使能、下载和中断引脚。如果固件没有开启引擎时钟，该设备会保持隐藏，因为此时访问引擎会使手机卡死。**已完成，真机可用。**
3. `munchnfc`（`windows/munchnfc`）是 NfcCx 的 UMDF 2 客户端。此移植没有 Windows I2C 或 GPIO 驱动，因此它自行映射寄存器并轮询中断引脚，不需要内核辅助驱动。**已完成，真机可用。**
4. 将两者安装到手机上并试用。**已完成（2026-12-29）。** 在 webauthn.io 上，带 PIN 的 FIDO2 安全密钥通过 NFC 完成了注册和验证。这说明没有 Android 时，芯片也能得到射频时钟。在另一台设备上已确认密钥中存有新凭据。睡眠一分钟后，密钥仍可使用。
5. 测试普通标签以及更长时间的睡眠。**部分完成（2026-12-29）。** 手机一碰到蓝牙耳机的 NFC 标签，Windows 就弹出了设置耳机的通知。

### Windows 驱动

- `genii2c.c` 包含 I2C 和数据包代码，不依赖 Windows。`test_genii2c.c` 使用模拟的引擎和芯片对其进行测试。
- 驱动不发送厂商命令，芯片保留 Android 写入的射频设置。NfcCx 本身仍可能写入标准 NCI 设置，驱动会要求它跳过数值已经正确的项目。
- 查找普通标签。卡模拟和安全元件均已关闭。NfcCx 无法完全关闭对其他手机的应答，因此驱动只允许范围最小的模式（主动模式，NFC-A）。
- 日志位于 `C:\Windows\Temp\munchnfc.log`；如果该位置不可写，则位于 LocalService 帐户的临时文件夹。日志达到 1 MB 后停止写入。日志不记录标签的内容和序列号。
- `Build munchnfc` 工作流会生成测试签名的驱动包。v1.1.0 之后的预发布版和正式版都附带该驱动包（`munchnfc-arm64.zip`）。使用前需要带有 `MNFC0001` 设备的固件、开启 Windows 测试签名，并将 `munchnfc-test.cer` 导入本机的"受信任的根证书颁发机构"和"受信任的发布者"存储区。然后运行 `pnputil /add-driver munchnfc.inf /install`。

### 待确认

- 其他普通标签（例如 NDEF 贴纸）以及写入标签。目前只试过 FIDO2 密钥和耳机的配对标签。
- 超过一分钟的睡眠。
- 读取距离。密钥需要仔细对准天线。Windows 检测到密钥时会播放 *NFP Connection* 提示音：移动密钥直到听见提示音，然后保持不动，直到登录完成。手机自带扬声器在 Windows 中不可用，因此需要蓝牙等其他音频设备。尚未与 Android 下的表现进行比较。
- 非接触式支付需要安全元件和钱包支持。本次调查只覆盖 NFC 标签。

## 指纹识别

另见[英文指纹识别调查](fingerprint-investigation.md)和[简体中文版本](fingerprint-investigation.zh-CN.md)。
