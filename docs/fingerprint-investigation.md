# Fingerprint reader investigation (munch)

**English** | [简体中文](fingerprint-investigation.zh-CN.md)

Windows on munch does not support fingerprint sign-in. The power button still works, and you can sign in with a PIN or password.

## Findings

The [munch device tree](https://github.com/LineageOS/android_kernel_xiaomi_sm8250/blob/lineage-24.0/arch/arm64/boot/dts/vendor/qcom/munch-sm8250.dtsi) lists both FPC and Goodix sensors. It shows the reset, interrupt and power connections. It leaves out the data bus.

The [Android FPC kernel driver](https://github.com/LineageOS/android_kernel_xiaomi_sm8250/blob/lineage-24.0/drivers/input/fingerprint/fpc/fpc1020_tee.c) appears to rely on a signed vendor app in TrustZone to talk to the sensor and match fingerprints. The [Qualcomm Windows driver package for Kona](https://github.com/WOA-Project/windows_silicon_qcom_kona) ships a biometric app for Qualcomm's reference hardware. Whether it works with either munch sensor is unknown.

This was a source review. Windows enrollment and matching have yet to be tested on the phone. There are no plans for a driver.
