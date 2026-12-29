# PCIe / Wi-Fi 初始化实验（MunchPcieDxe）

[English](pcie-wifi-experiment.md) | **简体中文**

第一次测试完全在固件中进行。固件为 QCA6390 Wi-Fi/蓝牙芯片供电，训练 PCIe 根复合体 0 的链路，并在手机上读到端点 ID `17CB:1101`（2026-11-19，CI `bc56775`）。寄存器资料在本地文件 `.dl/notes/wifi.md` 中，未纳入 Git。

## 驱动做了什么（`Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe`）

这个测试构建和触摸屏驱动一样，在 ReadyToBoot 时运行。每一步都会显示结果，并写入 ESP 的 `\munch-pcie.log`。启动画面停留 20 秒。

1. 通过 GCD 映射 `0x01C00000+0x10000`（PARF/PHY）和 `0x60000000+64 MB`（DBI、iATU、配置及 MEM 窗口），没有改动 munch 的内存映射。
2. 发出 RPMh 投票：`ldoa5` 0.88 V、`ldoa9` 1.2 V（PHY）、`smpa6` 0.95 V、`smpa4` 1.8 V、`smpa5` 1.9 V、`smpc8` 1.35 V（芯片），以及 BCM 投票 `CN0`、`SN6`、`SN9`、`SN12`（配置 NoC、PCIe 从端和主端通路）。将 cmd-db 中的所有名称写入日志。
3. 拉高 `WLAN_EN`（GPIO 20），保持 PERST#（GPIO 79）为低电平，CLKREQ#（80）复用为 `pci_e0`。
4. 开启 GDSC `pcie_0_gdsc`，配置 GCC 时钟（aux、refgen 100 MHz、slv/mstr axi、cfg ahb、slv q2a、phy aux、`wifi_clkref_en`、TBU），触发 BCR。**首次访问 PARF 前检查时钟状态。**
5. 初始化 PARF，写入下游设备树中的 QMP PHY 表（99 次写入），等待 PLL 锁定，配置 pipe 时钟。
6. 等待 100 ms 后释放 PERST#，再等 100 ms，配置 DBI 根端口并启用 LTSSM，轮询 DLLLA 1 秒。
7. 设置 iATU 区域 0（CFG0 → `0x60100000`，目标 01:00.0）和区域 1（MEM `0x60300000`..`0x63FFFFFF`），读取 01:00.0 的配置空间。

`BT_EN`（GPIO 21）由 `MunchBtDxe` 控制。两个驱动对相同电源轨请求的电压一样。第一次测试时分别运行，便于区分各自的输出。

## 如何看结果

| 屏幕或日志中的最后一行 | 含义 |
|---|---|
| `MunchPcie: QCA6390 FOUND` | 端点已找到。下一步是在 DSDT 中加入 MCFG 和 `PCI0`，再测试 Windows 驱动。 |
| `01:00.0 vendor/device ffffffff` | 链路已建立，但配置空间读取失败。检查 iATU 区域 0 的设置（CFG0 或 CFG1、目标地址）。 |
| `link DOWN` 和 LTSSM 状态 | 链路训练失败。状态 `00` 是 detect，表示未看到端点（检查芯片供电、WLAN_EN、PERST 和 refclk）。卡在 polling 或 config 时检查 PHY 表或 lane 配置。 |
| `phy NOT ready` | PLL 没有锁定，检查 refgen 或 aux 时钟及 PHY 电源轨。 |
| `clk ... stuck off` 或 `gdsc did NOT power on` | 电源或总线投票有问题。检查 BCM 日志，`not in cmd-db` 表示名称有误，日志文件列出了所有名称。 |
| 第 N 步后画面冻结 | 第 N 步首次访问时总线挂起。日志保留了到这一步开始前的内容。 |

## 首次运行要确认的问题

- 实际需要哪些 `bcm` 名称和档位（日志里有 cmd-db 的转储）。
- WLAN_EN 和 PERST# 之后各等 100 ms 是否足够。
- munch 无线模块的 PCI 子系统 ID（用于 Windows INF）。
- SMMU、MSI 和 IORT 是否需要改动。本轮未涉及这些部分。

## 当时未完成的工作

ACPI（MCFG、不带 `_DEP` 的 `PCI0` 节点、核对 MADT 的 MSI 帧）、I/O 窗口、ASPM 策略和 Windows 驱动安装尚未完成。调试固件仍会在开机时暂停 20 秒。

## 第二次运行结果（提交 bc56775，日志 `.dl/pcie-ci2/run2.log`）

- 第一次运行（提交 4cf7f66）卡在 "phy NOT ready (status 0x69)"。供电、BCM 投票、GDSC、时钟和 PARF 访问均正常，QMP PLL 始终没有锁定。
- 修复方法和主线一致：先开启 pipe 时钟分支（GCC vote bit 4），再应用 PHY 表。初始化方案 A 随即报告 READY（状态 0xA6，bit 6 清零），无需测试 B 和 C。
- 启用后 1 ms 内，LTSSM 从 00 进入 0x11（L0），显示 `link UP`，速率为 Gen2 x1。LNKCAP 表示支持 Gen3，当时没有升速。DLLLA 已置位，`lnksta B0120008`。
- 端点 01:00.0 的厂商和设备 ID 为 17CB:1101，子系统为 17CB:0108。ARM64 的 `qcwlan6800sc8180.inf` 已包含这个硬件 ID，应该不用改 INF。类别 02:80:00（网络、其他），修订号 01。BAR0 为 64 位内存，尚未分配，Windows/ACPI 会将其放在 `0x60300000..0x63FFFFFF`。
- cmd-db 有 135 个条目，完整列表在日志中。用到的 BCM 名称 CN0/SN6/SN9/SN12 和 VRM 名称都存在。`qphy.lvl`、`cx.lvl` 等 ARC 资源也存在，但没有使用。
- 固件保持芯片上电及链路连接，随后 Windows 正常启动。

## 下一步

1. 移除分级尝试，只保留方案 A。像触摸驱动一样，去掉 20 秒暂停和详细的屏幕输出。
2. 添加 MCFG（`0x60000000`，段 0，总线 0-1）及 `PCI0` 节点（`PNP0A08`，无 `_DEP`、无电源资源，`_OSC` 禁止 ASPM），配置 I/O 窗口，将 MADT 的 MSI 帧范围与 RC0 使用的 SPI 中断核对。
3. 在 Windows 安装 `qcwlan6800sc8180`（Windows Update 或 WOA-Project Qualcomm-Reference-Drivers 8180_CLS），确认不带 PEP 能否启动。若不能，检查 DMA/SMMU（IORT）。

## Windows 侧（2026-11-19，CI 406018e 和 55b8ec1）

- **ACPI 和枚举可用。** MCFG 和不带 `_DEP` 的 `PCI0` 让 Windows 启动 `ACPI\PNP0A08`。通过 ELBI CS2 禁用根端口的 BAR（`ELBI+0xA4`，BAR 寄存器为大小掩码，写 0）后，根端口（17CB:010B）可以启动，Windows 枚举出 `PCI\VEN_17CB&DEV_1101&SUBSYS_010817CB&REV_01`。修复 CS2 之前，根端口报 CM_PROB_NORMAL_CONFLICT（0xC0000018）。
- **ECAM 防护。** PARF ECAM 基址 0x380，加两个阻挡窗口（0x360-0x378、0x398-0x3B0，`SYS_CTRL` 的 bit 26 和 30），让 Windows 枚举期间探测的这些地址都返回 FFFFFFFF，未再挂起。展开的 iATU 寄存器（0x60001000）位于根总线的阻挡窗口内，因此先设置 iATU。
- **MMIO 可用。** 固件探测表明 BAR0 是 1 MB 的 64 位区域，放到 0x60400000 后可以读到有效的 MHI 寄存器值（MHIREGLEN 0x100、MHICFG 0x00800080、CHDBOFF 0x300）。MHIVER 位置读到 DEADBEEF，表示芯片尚未启动。iATU 的 MEM 窗口和链路正常。
- **驱动 `qcwlan6800sc8180`。** 来自 WOA-Project Qualcomm-Reference-Drivers 8180_CLS，属于专有驱动，仓库未收录。
  - 1.0.1860（200.0.80.0，2022）能够绑定和加载，但 `StartDevice` 失败（问题 10，0xC0000001）。NDIS 事件 5006 记录 "The version number is incorrect for this driver"。
  - 1.0.2140（200.0.112.0）和 1.0.2160（200.0.117.0）报停止代码 0x7E 或 0x50。`qcwlan.sys` 在 RVA 0x1b6580 发生访问冲突。该处是 `read32` 调用的 BAR 窗口选择辅助函数的第一条指令，读取驱动的全局上下文指针。调用来自 `+0x1b64e8` 和 `+0x1b35a4`，后一处是 `+0x1b3370` 函数中填充 256 KB 表的代码。看起来是启动失败并释放全局上下文后，工作线程仍读取寄存器，BAR 本身看不出异常。
  - 各版本可能都在更早的启动步骤中拒绝了芯片或平台，可能涉及版本检查。`+0x1ad970` 从 BAR+0x224 读取 SoC 硬件版本，保存在 ctx+0xca10/0xca14。没有找到拒绝启动的代码。
- **不启动 Windows 时读取崩溃转储。** CrashDumpEnabled=3 时，小型转储留在 `pagefile.sys` 偏移 0，直到下次启动 Windows（`PAGEDU64`）。`.dl/wlan-drv/parse_dump.py` 可以解析它，triage 头偏移都是绝对偏移，驱动列表步长 0x90，DllBase 位于 +0x38，名称池按 8 字节对齐。用 Apple 的 `objdump -d` 查看驱动反汇编（coff-arm64）。
- **芯片标识（固件探测，65963b7）。** `SOC_HW_VERSION`（BAR+0x224）= `0x400A0200`，即主版本 2、次版本 0，对应 `wlanfw20.mbn` 支持的 QCA6390 v2.0。`PCIE_SOC_GLOBAL_RESET`（0x3008）= 4，BAR 窗口选择（0x310C）= 0x40000000（窗口已启用，窗口 0）。端点配置空间正常：PM cap @40、MSI cap @50（32 个向量、32 位地址、逐向量掩码）、PCIe cap @70（Gen2 x1，支持 ASPM L0s+L1，ASPM 控制关闭），扩展能力为 AER（0x100）、0x19（0x148）、0x17（0x158）。子系统 17CB:0108、类别 02:80、修订号 01。1.0.2140 在崩溃前也记录了 5006（"version number is incorrect"），说明各构建都会在启动阶段拒绝某项条件。
- **固件探测留下的状态会卡住 Windows。** BAR 探测在端点上保留了已分配的 BAR0，并打开了 memory 和 bus-master，随后 Windows 一直卡在转圈画面，其中一次发生在首次启动。不带探测的 406018e 每次都能启动。探测现由默认关闭的 `MUNCH_PCIE_BAR_PROBE` 控制，启用时也会恢复 BAR0 和 command。交给 Windows 前应恢复端点原状（关闭解码，BAR 为 0）。
- **Windows 判定驱动导致崩溃后会禁用它。** `Services\qcwlan\Start` 当时已是 4。安装途中崩溃还可能留下截断的 `drivers\qcwlan6800sc81.sys`（2 MB），NTFS-3G 删除时会报 I/O 错误。
- **待查。** 尚不清楚启动时为何拒绝芯片。可能是芯片版本（可把固件读到的 BAR+0x224 和窗口内寄存器与 ath11k 的 QCA6390 表比对）、缺少高通笔记本提供的平台数据（RP1 下的 ACPI 伴随设备或 `_DSD`、PEP 提供的资源），或者该 Windows 构建对 WDI/NDIS 的要求。

## Wi-Fi 驱动第三轮（伴随节点与驱动存储损坏）

- `RP1.WLN0`（`_ADR 0`，无 `_DEP`）可以关联（`DEVPKEY_Device_BiosDeviceName = \_SB.PCI0.RP1.WLN0`，位置路径包含 ACPI 节点）。驱动没有读取 ACPI 属性，字符串中只有注册表键。加入伴随节点后，1.0.2000 仍会崩溃。
- 从 1.0.2000（2023 年 7 月）到 1.0.2160 都出现同一类崩溃。`qcwlan.sys` 在 RVA 0x1b5018（2000）或 0x1b6580（2140、2160）访问冲突，都是读取芯片寄存器时加载 `[global + 0xa7c4]` 的指令（BAR+0x310C 是类似 ath11k 的 BAR 窗口选择寄存器）。全局上下文指针在 `MiniportInitializeEx` 分配适配器后设置（2160 的 RVA 0x2c594），在停止或清理路径中清除（0x2a8f0）。因此判断是后续初始化步骤失败，执行清理后，工作线程仍在读寄存器。初始化失败时 NDIS 记录事件 5006（"version number is incorrect"，`NDIS_STATUS_BAD_VERSION`）。未确定具体失败步骤，状态由下层返回。
- 不要每次蓝屏后都执行 `fsck.ntfs -d` 或 `ntfsfix -d`。它会清除 NTFS `$LogFile`，丢掉 Windows 最后尚未提交的元数据。多次安装崩溃后，出现了这些情况：DRIVERS hive 内有驱动包记录，但 `DriverStore\FileRepository` 下的目录为空（`pnputil /add-driver` 报 "The system cannot find the file specified"）；磁盘上有包但注册表没有对应记录；Windows 复制的文件被回滚；`Get-WindowsDriver` 报 "configuration registry database is corrupt"；DRIVERS hive 为 dirty，序列号 63/62。保留原件，将 hive 的次序列号改成与主序列号相同并修正头部校验和（2 字节），当时修复成功。读日志和转储尽量用只读挂载（`mount.ntfs -o ro`），只有要写文件时才用读写挂载。
- **当时 Windows（B 槽）留下的状态。** 驱动存储中有 `qcwlan6800sc8180.inf_arm64_3de23d1344b59ad5`（2140 的文件）和 `..._66e78231ad6de634`（空目录），并有 `C:\munch-wlan*` 目录。CrashControl 为小型转储、不自动重启。最后一次崩溃后 SYSTEM 和 DRIVERS hive 为 dirty，Windows 会在下次启动重放日志。

## Wi-Fi 驱动第四轮（芯片读不到 RAM）

- 驱动无需改注册表就能向 ETW 输出明文。Provider 为 `{bb6f5b93-635c-47be-816f-e895e77064a8}`，开启所有关键字，级别 0xff。先启动 `logman` 会话，再用 `pnputil /restart-device` 重启网卡。1.0.1700 验证可用，未试其他版本。
- 1.0.1700 能安装，但报代码 10。BAR0 访问、硬件版本（2.0）和 16 条 MSI 消息都正常。三次尝试均停在 `MHIDownloadSBL: ERROR - image transfer failed`，`ERROR_DBG1 0xffe34000` 是普通 RAM 中的镜像地址，`ERROR_DBG3 0x40000`。
- 当时怀疑 PARF 的 BDF 到 stream ID 表和 apps SMMU 都没有设置，尚未证实。手机设备树把 00:00.0 映射到流 0x1C00，把 01:00.0 映射到 0x1C01。构建里没有 IORT。
- `MunchPcieSmmu.c` 填充该表，为两个流设置直通条目。此时芯片能访问全部内存。这个设置用于初调，发布版本需要真正的映射，比如 IORT 加 Windows DMA 重映射。
- 第一版结果（9611d52）：S2CR 写入 "bypass"，读回却是 "fault"，因此使用了 context bank 的替代方案。下载仍失败，但 `ERROR_DBG1` 和 `DBG3` 都是 0，在 233 ms 后停止。
- 下一轮按高通 Android 驱动处理 `dma-coherent` 设备的方式，将不翻译地址的访问设为可写回缓存（`SCTLR` 0x0A1F0000），以检验芯片是否读到了过期的 RAM 内容。
- 可缓存版本结果（3998534）：SMMU 接受设置，失败现象完全相同。过期的 RAM 内容不是唯一可能的原因，也可能与故障无关。

## 固件下载自检（`MunchPcieSelfTest.c`）

直接由固件执行 BHI 下载，不启动 Windows。这是诊断功能（`MUNCH_PCIE_LOAD_TEST`），正常使用时设为 FALSE。结果记录在 `\munch-pcie.log`。测试结束后，芯片会断电、重新上电并初始化。镜像来自 ESP（`\munch-repair\wlan-1700\wlanfw20.mbn`），不得提交到仓库。

这次修改也和 Android 一样写入 `PARF_SYS_CTRL` = 0x365E。旧代码清除了 bit 7，本应清除 bit 29（MAC_PHY_POWERDOWN_IN_P2_D_MUX_EN）。

**第一版（ad9f7d1），每次 512 KB。** Windows 镜像、Android 镜像、放在奇数地址的镜像，以及只留在 CPU 缓存里的镜像均在 329-339 ms 内加载，没有 SMMU 或 AER 错误。空白镜像在 170 ms 后被拒绝，报 `EF128100`。因此内存访问、缓存一致性和 Windows 镜像本身没问题。`EF128100` 表示芯片读到了镜像，但未接受。尚未确认加载后的代码能否运行，100 ms 后执行环境读数仍为 0。

第六个用例曾故意去掉芯片的 SMMU 条目。手机卡住，必须重置，因此删除了这个用例。

**相同固件关闭自检后启动 Windows（d247b82）。** 仍报代码 10，232 ms 后出现 `EF110000`，`DBG1` 和 `DBG3` 都是 0。修正 `PARF_SYS_CTRL` 没有帮助。

**Windows 的不同之处。** 驱动上报 256 KB（`BHI_IMGSIZE` 为 0x40000），Linux 和这项测试都上报 512 KB。驱动日志中缓冲区地址为 0xFFE34000。镜像的 bootloader 段结束于文件偏移 0x27470，因此 256 KB 仍可能够用。

**第二版。** 512 KB 和 256 KB 分别在低地址与 0xFFE34000 各测一次，最后测试 256 KB 的空白镜像。下载成功后最多等 2 秒，观察执行环境是否改变。

- 如果 256 KB 在低地址加载失败，问题是大小。
- 如果仅 0xFFE34000 失败，问题是该内存位置。
- 如果四项都能加载，就检查 Windows 驱动的其他操作，比如复位顺序、MSI 或省电。

**第二版结果（f66e984）。** 四项均在 339 ms 内加载，没有 SMMU 或 AER 错误。空白镜像在 170 ms 后被拒绝，报 `EF128100`，`DBG1` 和 `DBG3` 中能读到地址和大小。正常下载后执行环境仍在 0 停留了 2 秒，仍不清楚加载的代码有没有启动。

由此排除了镜像大小、内存地址、缓存一致性及固件文件损坏。Windows 的 `System32\drivers\wlanfw20.mbn` 与测试文件相同。驱动约在下载前 20 ms 复位芯片，因此此前的寄存器写入不太可能是原因。PCI 配置（MSI、负载大小）和主机侧设置会保留。

**MSI 编号与这条链路不一致。** `Silicon/Qualcomm/sm8250/AcpiTables/Madt` 中的 MSI 帧从 INTID 832 开始，Windows 驱动也记录了 `endpoint base data = 0x340`（832）。Android 设备树将 800-831 分给 pcie0（Wi-Fi 链路），832-863 分给 pcie1，864-895 分给 pcie2，目标地址都是 0x17A10040。当时还无法确认这一差异会不会影响下载。

**第三版。** 每次把 256 KB 放在 0xFFE34000。分别测试关闭 MSI、从 832 开始（Windows）、从 800 开始（Android）、从 832 开始并用双方都支持的最大负载大小，以及翻转一个字节的镜像。记录 GIC 中哪些中断变成 pending，再关掉 MSI、清除这些中断并恢复负载大小。

- 某个 MSI 用例若报 `EF110000`，原因在中断。如果只有 832 失败，则 MADT 给 pcie0 的基址有误。
- 如果只有更大的负载失败，原因是包大小。
- 如果损坏镜像报 `EF110000` 且 `DBG` 为 0，说明 Windows 中芯片拿到了错误的数据。
- 如果都不是，检查 Windows 主机侧的配置寄存器、内存属性和 `_CCA`。

**第三版结果（8a51691）。** 开启 MSI 后代码可以运行。执行环境立即切到 1（SBL），MHI 状态为 0x101，消息 0 在 GIC 中变成 pending。基址用 832 或 800 都可以，因此 MADT 的基址不匹配没有阻止下载。关闭 MSI 时，代码能加载但没有状态回报。根端口只支持 128 字节负载，所以更大负载的用例实际没测到。代码段中一个字节出错时，372 ms 后报 `EF0A0104`，`DBG1` 和 `DBG3` 均有值，和 Windows 中的错误不同。

**Windows 驱动在下载前的操作。** 从 1.0.1700 的反汇编和跟踪时序看，它先清除 MHI 和 BHIe 寄存器，将 SoC 全局复位保持 50 ms，等 20 ms 后写 MHI 复位，再过 20 ms 敲 doorbell。它不写 `BHI_INTVEC`，也不检查 boot ROM 是否就绪，因为两种情况下执行环境读数都可能是 0。`DBG1` 和 `DBG3` 通常会重复镜像地址和大小，但在 Windows 下读到 0。过早敲 doorbell 可以解释这一点，不过没配置 SMMU 时使用相同驱动仍能读到地址。

**第四版。** 在 0xFFE34000 放置 256 KB 并开启 MSI。依次测试驱动原有步骤和间隔、去掉最后一次等待、文件头损坏、哈希表头损坏，以及只保留前 4 KB。镜像只有 SHA-256 哈希，没有签名。原实验用这些用例对照不同损坏对应的错误码。

- 如果原有步骤报 `EF110000`，原因在执行顺序或时机。
- 如果只有省略等待的用例报错，原因可能是 Windows 敲 doorbell 时 boot ROM 还没准备好。
- 如果损坏镜像能报同样的错误，Windows 中的芯片可能读到了错误内容，可用测试结果区分出错位置。

**第四版结果（5332512）。** 驱动的原始步骤和等待都有效，339 ms 后加载并启动。省略最后一次等待后，芯片 1 秒内没有应答（错误 0）。损坏文件头在 178 ms 后报 `EF0A0104`，4 KB 镜像在 177 ms 后报 `EF0A0125`。改动哈希表中的一个字节后，镜像仍能加载和启动。没有 SMMU 或 AER 错误。因此在 Windows 之外没有复现 `EF110000` 且 `DBG1` 为 0 的现象。实验排除了驱动的操作顺序、时机以及这几类内容错误。

**第五版。** 在操作系统启动前按驱动的步骤下载一次，再在 `ExitBootServices` 结束时、其他驱动的处理程序执行完之后下载一次。第二个结果只在屏幕上显示 10 秒，因为那时已不能写文件。下载前会打印 PCIe 的电源、时钟、链路状态，并检查 SMMU 条目。任何一项消失就不下载，否则手机可能冻结。

- 若第二次下载报 `EF110000`，原因可能是在交接时固件关闭了某项资源。
- 若两次都成功，问题就在 Windows 随后的操作中，例如 PCIe 设置、电源管理或内存访问。

**第五版结果（48e62ed）。** 在 `ExitBootServices` 结束时也能下载，339 ms 后加载和启动，无 SMMU 或 AER 错误。固件交接时关闭的资源可以排除。Windows 报告的链路设置与固件测试相同：Gen2 x1、128 字节负载、512 字节读请求，ASPM 关闭。

**深度空闲也不是原因。** 把 Windows 限制在最浅的 CPU 睡眠状态后（C3 时间从 55% 降至 0%），驱动仍然同样失败。下载期间驱动会忙等，平台在这段时间本来也不会睡眠。

**接下来在 Windows 内测量（`windows/munchpeek`）。** 用手动启动的内核驱动，在重启 Wi-Fi 设备前开始记录。它跟踪根端口配置空间、PARF、PCIe 电源和时钟、SMMU 条目和故障寄存器的每次变化，把 0xFFE34000 处 RAM 与固件文件比对，并在各次尝试之间抓取芯片配置空间快照。日志写到 `C:\munch-peek\munch-peek.log`。

**munchpeek 第一次运行。** 三次失败期间，CPU 看到的 RAM 镜像都正确，电源、时钟和 SMMU 条目没有变化，链路保持在 L0，两侧都没有 PCIe 错误。与固件测试的区别是，尝试开始前芯片的 SMMU context bank 就有一个一直存在的故障（FSR 2，在 0xFB460000 进行的读访问）。固件测试结束时 FSR 为 0，而且每轮开始前都会清掉旧故障。

**后来被排除的假设。** SCTLR 的 HUPCF = 0，因此 SMMU 可能在故障清掉前拒绝芯片的所有后续访问。munchpeek 的一个版本（a8b4fd5）在重启 Wi-Fi 设备前清除一次旧故障，再记录是否产生新故障。0xFB460000 的读请求来源不明。

**结果。** 清除旧故障后没有出现新故障，三次尝试仍像以前一样失败（`EF110000`，DBG1-3 = 0，232 ms）。旧故障的地址每次开机都可能不同，随后去掉了清除逻辑。

**下一步补齐两处对照。**

- 自检原先用自己的设置，BAR0 位于 0x60400000，根端口配置也不同。现在分别用原设置和 munchpeek 在 Windows 里看到的设置运行。Windows 的 BAR0 位于 0x63F00000，根端口 command 为 0x0407，从属总线为 1，I/O 窗口为 0x00F0，可预取窗口为 0x0001FFF1，芯片链路控制设置了 common clock 位。
- 原先只从代码了解 Windows 驱动写给芯片的内容。munchpeek 现在会在芯片开启 0.9 秒及 1.5 秒后、各次尝试之间读取 MHI 和 BHI 寄存器（BAR0 + 0..0x2FF）。自检也记录相同寄存器。

**结果（ad18079）。** 固件测试使用 Windows 的设置也能在 339 ms 内加载，排除了这两处差异。Windows 中芯片收到的镜像地址、大小和中断向量与自检相同。失败后 `BHI_STATUS` 读到 `FFFFFFFF`，调试寄存器为 0，可能表示 boot ROM 崩溃。

**自检还缺的步骤。** 从驱动代码看，启动时先设置 hot reset 位（0x1E402BC，bit 4），等 100 ms，再设置 MHI host reset 位（0x1E40270，bit 31）。两位保持置位时复位芯片。原自检中间多了一次复位，会清掉第一位。驱动还像 Linux 的 ath11k 一样设置芯片 PCIe PHY 的四个寄存器（0x1E0C0AC = 0x10、0x1E0C628 = 0x02、0x1E0C62C = 0x52、0x1E0C634 = 0xFF），并清除 MHI 寄存器 0x74。

自检改为每次启动跑三遍：对照组、采用该复位顺序、同时写入 PHY 寄存器。每遍都记录修改前后的寄存器。操作系统交接时的测试（`MUNCH_PCIE_HANDOVER_TEST`）关闭。

**结果（bac02b2）。** 三遍都能加载，耗时均为 339 ms。PHY 寄存器的默认值是 00、00、52、19，日志确认写入了新值。驱动写入芯片的这些内容可以排除。

**下一步，在 Windows 内停用高通驱动后做同样的下载。** 禁用 Wi-Fi 设备后，`windows/munchload` 执行自检对照组的下载步骤，分别使用不缓存的缓冲区、缓存缓冲区，以及在等待时让处理器睡眠。能加载则查高通驱动的操作，不能加载则查 Windows 让手机进入的状态。测试先检查电源、链路、SMMU 和根端口，遇到不一致就停止。

**结果（munchload，b7c7f57）。** 关闭高通驱动后，Windows 内的下载仍以相同方式失败：232-233 ms 后报 `EF110000`，`BHI_STATUS` 为 `FFFFFFFF`，调试寄存器为 0。是否缓存、忙等还是睡眠都一样。内存中的镜像没有问题，没有 SMMU 或 PCIe 错误，而且同一次启动中固件已成功加载同一文件三次。故障与 Windows 下的手机状态有关，不需要高通驱动参与就会出现。

**下一步，对比手机状态。** `MunchPowerDump.c` 记录 PMIC 供电和时钟缓冲器、电源控制器 mailbox 中的请求、PCIe 时钟以及芯片引脚状态。自检记录在 `munch-pcie.log`（以 `power` 开头的行），munchload 记在 `munch-load.log`。若芯片某路供电低于 MunchPcieDxe 的请求值，munchload 会重新请求并再下载一次。

**结果（002be16）。** Windows 内三次下载照旧失败，同一次启动中固件已经成功下载同一文件三次。两边读出的芯片供电、引脚和 PCIe 时钟一致。这些状态是在下载前抓取的，无法排除传输中的瞬时跌落。

**下一步，检查芯片状态。** munchload 测试前芯片处于 D3，而固件自检之前没有试过 D3。

- 自检增加两轮，一次在 D3 停留 1 秒后下载，一次用 `MunchChipCycle.c` 给芯片断电并重新上电（控制 WLAN_EN 和 PERST#，不复位控制器）后下载。
- 如果 Windows 内的下载全部失败，munchload 同样会给芯片断电重上电，再试一次。它会记录芯片配置空间与 Windows 留下的设置有何差异。如果下载成功，就写回 Windows 的设置并再试一轮。
- 如果重上电后能加载，说明芯片原先的状态有问题。如果仍失败，就检查手机侧状态。

**结果（a7f67ce）。** 在 D3 停留 1 秒后，固件仍能加载。芯片断电重上电这一步在固件和 Windows 中都失败，日志也一样。芯片断电后，根端口仍报告链路活跃（`B0110008`），此后芯片没有应答。Windows 中三次常规下载照旧失败。

**断电重上电的第二版。** 像初始化时一样，额外触发 PCIe 控制器和 PHY 的复位脉冲，随后写回控制器设置。只有在同一次启动中自检的第五次下载成功，munchload 才会运行这一步。脚本在 `munch-pcie.log` 中查找 `self-test 5: LOADED`。结果的判读方式不变。

**结果（ddd1db6）。** 链路在 1 ms 后恢复，芯片也能应答，但测试 5 在 517 ms 后被拒绝。芯片报 completion timeout（AER 不可纠正错误 `00004000`），其内存读请求没有得到响应。因此 munchload 在 Windows 中跳过重上电，三次常规下载仍旧失败。复位后的恢复流程漏掉了初始化写入的一项：总线地址到 stream ID 的映射表（PARF + 0x2000）。现在会保存、恢复并检查该表，若丢失则记录到日志。

**结果（22e779e）。** 复位确实清掉了表，恢复后固件里的测试 5 可以加载。Windows 中也能完成断电重上电，但随后的下载仍失败，现象变成 171 ms 后报 `EF128100`，同时记录了镜像地址和大小，没有 AER 错误。固件收到空白镜像时也会这样报错（170 ms）。同一轮的前三次下载仍是 232 ms 后报 `EF110000`。这可能只是芯片在先前失败后给出的响应，尚未证实。若是如此，在已经失败过的芯片上做的 Windows 实验，包括清除旧 SMMU 故障，都不足以单独下结论。

**再次检查旧故障。** 每一轮有记录的 Windows 测试中，芯片的 context bank 都带着一个故障（FSR 2）。`SCTLR` 的 HUPCF 和 CFRE 均为 0，在故障状态保留期间，SMMU 可能对后续读取返回全零。munchload 改成在断电重上电之后、第四次下载前清掉故障。如果这次能加载，就应在 `MunchPcieSmmu.c`（HUPCF）中修正。故障来源仍待查。

**结果（14963de）。** 断电重上电后清掉旧故障（FSR 2 → 0），Windows 中第四和第五次下载均在 339 ms 完成，加载的代码也能运行（执行环境为 1，MHI 状态为 0x101）。使用 Windows 设置的 PCI 配置也一样，未出现新故障。上一轮唯一不同是没有清除故障，下载失败。之后重新启用高通驱动，它还是报代码 10。没有录到驱动消息，原因不明。

**固件修改。** 将 `SCTLR` 设为 0x0A1F0100。HUPCF（bit 8）让 SMMU 在记录了先前故障时仍能处理芯片请求。故障的来源尚不清楚。它是读取时的一级地址转换故障，每次启动出错的地址不同，尽管该 context bank 未启用地址转换。

**结果（c7edd85）。** SMMU 接受了 HUPCF（`SCTLR` 读到 0A1F0100），但高通驱动仍以代码 10 和 `EF110000` 结束。这份跟踪在第一次尝试很久以后才开始，而第一次尝试发生在 Windows 启动期间。

**下一项怀疑是 4 GB 以上的地址，尚未证实。** 手机有 12 GB 内存，大部分位于 4 GB 以上。芯片使用 32 位 context bank（`CBA2R.VA64` = 0），故障日志里只记录了地址的低半部分。此前自行下载使用的缓冲区均低于 4 GB。固件改用 64 位地址（`CBA2R` = 1、`TCR2` = 0x38002），并增设两项从 4 GB 以上缓冲区下载的测试。

- 测试 6 沿用 32 位 bank。若猜测成立，应因故障（FSR 2）被拒绝。
- 测试 7 先给芯片断电重上电，再用 64 位 bank，预期能加载。
- 若两项都加载成功，问题不在 4 GB 以上的地址。若两项都失败，只改成 64 位仍不够。

**结果（6cfcf29）。** 使用 64 位 bank 后，高通驱动 1.0.1700 可以启动、列出网络，并用 5 GHz、802.11ax 和 WPA2-Enterprise 连接。链路显示 573/573，能打开网页。重启网卡和手机后 Wi-Fi 仍正常。UEFI 在 4 GB 以上没有可用内存，因此测试 6 和 7 没有运行。与失败版本相比，bank 设置是唯一的功能改动，所以地址位宽很可能是原因，仍缺少直接对照。

当时仍有以下问题：

- 驱动默认使用通用板级文件（`bdwlan.elf`，board ID 0xFF）和通用 MAC 地址。Android 在这台手机上加载 `qca6390/bd_l11r.elf`。将文件保存为 `System32\drivers\bdwlan.eff` 后，驱动改为加载它，跟踪日志已有记录。注册表值 `MacAddress` 可以使用手机本身的地址。参阅[英文硬件说明](windows-hardware-notes.md#wifi)和[简体中文配置步骤](windows-hardware-notes.zh-CN.md#wifi)。
- 该 bank 不做地址转换，因此芯片能访问手机的全部内存。测试中使用了该设置，发布前需要重新评估。
- 当时还没测吞吐量、持续使用、睡眠和 Wi-Fi 与蓝牙同时使用。后来的测试确认，长时间睡眠唤醒后 Wi-Fi 可以重新连接。参阅[当前英文硬件说明](windows-hardware-notes.md#wifi)和[简体中文版本](windows-hardware-notes.zh-CN.md#wifi)。

## 正常使用的固件

`MUNCH_PCIE_LOAD_TEST` 设为 FALSE 时，正常启动会跳过测试下载、屏幕输出和 8 秒暂停。固件仍在 ESP 写日志，并在重新上电前让芯片断电 100 ms，因为重启后芯片可能还在运行上一次的固件。`MUNCH_QUIET_BOOT` 隐藏 USB、OTG、时钟和触摸驱动的状态消息。启动菜单提示、触摸驱动和启动管理器的错误仍会显示。
