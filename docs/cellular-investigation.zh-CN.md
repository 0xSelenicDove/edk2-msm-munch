# 蜂窝网络调查（munch）

[English](cellular-investigation.md) | **简体中文**

munch 上的 Windows 无法使用蜂窝网络。需要联网时，可以使用 USB 网络共享或 USB 有线网卡。

## 调查结果

手机通过 PCIe/MHI 连接外置高通骁龙 X55（SDX55）基带。移植期间查看的 Windows 蜂窝网络组件要求使用集成式基带。目前还没有确认可用于 X55 的驱动方案。

这台手机在 Windows 下的基带枚举、SIM 卡检测和移动数据连接均无测试结果。
