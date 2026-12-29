# 指纹识别调查（munch）

[English](fingerprint-investigation.md) | **简体中文**

munch 上的 Windows 不支持指纹登录。电源键仍可正常使用，可以用 PIN 或密码登录。

## 调查结果

[munch 设备树](https://github.com/LineageOS/android_kernel_xiaomi_sm8250/blob/lineage-24.0/arch/arm64/boot/dts/vendor/qcom/munch-sm8250.dtsi)列出了 FPC 和 Goodix 两种传感器。设备树记录了复位、中断和电源接线，未注明数据总线。

从 [Android FPC 内核驱动](https://github.com/LineageOS/android_kernel_xiaomi_sm8250/blob/lineage-24.0/drivers/input/fingerprint/fpc/fpc1020_tee.c)来看，和传感器通信及比对指纹的工作似乎由 TrustZone 中经过签名的厂商应用负责。[高通 Kona Windows 驱动包](https://github.com/WOA-Project/windows_silicon_qcom_kona)随附了用于高通参考硬件的生物识别应用。它能否用于 munch 上的任一种传感器，仍不清楚。

这些结论来自源码审阅。尚未在手机上测试 Windows 下的指纹录入和比对，目前也没有开发驱动的计划。
