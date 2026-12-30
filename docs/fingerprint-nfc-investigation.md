# NFC investigation (munch)

**English** | [简体中文](fingerprint-nfc-investigation.zh-CN.md)

Notes from the 2026-12-28 source review. The NFC hardware and the proposed driver still need testing on the phone.

## NFC

### What is known

Munch includes [`xiaomi-sm8250-common.dtsi`](https://github.com/LineageOS/android_kernel_xiaomi_sm8250/blob/lineage-24.0/arch/arm64/boot/dts/vendor/qcom/xiaomi-sm8250-common.dtsi). That file describes the NFC wiring.

| Signal | Where |
| :--- | :--- |
| Bus | I2C, QUP wrapper 0, serial engine 1 (`0x984000`), up to 1 MHz |
| Address | `0x28` |
| SDA / SCL | GPIO 4 / 5, function `qup1` |
| Interrupt | GPIO 111 |
| Enable (VEN) | GPIO 83 |
| Firmware download | GPIO 110 (keep low) |
| Clock request | GPIO 7 |

The device tree lists an NXP controller that speaks NCI (`qcom,nq-nci`). The Android driver reads the exact model at startup. These notes have no model number yet.

The Android kernel drives the bus directly, so tag reading should work without a secure-world component. LineageOS lists NFC for all three munch variants, including the Indian model.

Windows on the test phone already has `NfcCx0102` registered. Microsoft's NFC class extension handles NCI, tag types and the Windows NFC interfaces. The device driver would move NCI packets between the extension and the controller. Microsoft provides a [sample](https://github.com/microsoft/Windows-driver-samples/tree/main/nfc/NfcCxSample).

The touchscreen uses serial engine 4 on the same QUP wrapper. The clock setup and register access in `MunchTouchDxe` and `munchfts` are a starting point for the NFC driver.

### Plan
1. The firmware probe (`MunchNfcDxe`) enables the serial engine 1 clock, configures the pins, and pulses VEN. It sends NCI `CORE_RESET` (`20 00 01 00`, keep configuration) and `CORE_INIT`, and logs replies to `\munch-nfc.log` on the ESP. **Done, the chip answers (2026-12-29).** It speaks NCI 2.0 and accepts both commands with status 0. Its reset notification is `60 00 0A 02 00 20 04 05 01 A4 01 10 60` (manufacturer 4, NXP; firmware 01.10.60). Leave the engine's hardware rate switching (DFS) on: a first version that turned it off without forcing the clock on got stuck in its first I2C command. Reading a tag has not been tried yet.
2. Add an ACPI device node for the serial engine's registers and the GPIO pages.
3. Write a UMDF 2 client for NfcCx. This port has no Windows I2C or GPIO driver, so the client would need direct hardware access to map the registers or a small kernel helper. Start by polling the interrupt pin, as `munchfts` does.

### Unknown
- Whether the bootloader loads I2C firmware into serial engine 1, and leaves it open to the normal world.
- Whether the chip gets its supply and reference clock without Android. The device tree lists no regulator for it.
- Sleep and resume.
- Contactless payments need the secure element and wallet support. This investigation covers NFC tags.

## Fingerprint

See the dedicated [fingerprint reader investigation](fingerprint-investigation.md).
