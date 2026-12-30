# NFC investigation (munch)

**English** | [简体中文](fingerprint-nfc-investigation.zh-CN.md)

Notes from the 2026-12-28 source review, updated with the phone test of 2026-12-29. NFC works in Windows with the `munchnfc` driver: a FIDO2 security key registers and signs in over NFC, and touching the tag in a pair of Bluetooth earphones makes Windows offer to set them up.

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

The device tree lists an NXP controller that speaks NCI (`qcom,nq-nci`). Android on the test phone reports chip ID `0xa4`, an NXP SN100.

The Android kernel drives the bus directly, so tag reading should work without a secure-world component. LineageOS lists NFC for all three munch variants, including the Indian model.

Windows on the test phone already has `NfcCx0102` registered. Microsoft's NFC class extension handles NCI, tag types and the Windows NFC interfaces. The device driver would move NCI packets between the extension and the controller. Microsoft provides a [sample](https://github.com/microsoft/Windows-driver-samples/tree/main/nfc/NfcCxSample).

The touchscreen uses serial engine 4 on the same QUP wrapper. The clock setup and register access in `MunchTouchDxe` and `munchfts` are a starting point for the NFC driver.

### Plan
1. The firmware probe (`MunchNfcDxe`) enables the serial engine 1 clock, configures the pins, and pulses VEN. It sends NCI `CORE_RESET` (`20 00 01 00`, keep configuration) and `CORE_INIT`, and logs replies to `\munch-nfc.log` on the ESP. **Done, the chip answers (2026-12-29).** It speaks NCI 2.0 and accepts both commands with status 0. Its reset notification is `60 00 0A 02 00 20 04 05 01 A4 01 10 60` (manufacturer 4, NXP; firmware 01.10.60). Leave the engine's hardware rate switching (DFS) on: a first version that turned it off without forcing the clock on got stuck in its first I2C command.
2. An ACPI device (`MNFC0001`, `nfc.asl`) gives Windows the serial engine's registers and the enable, download and interrupt pins. It stays hidden if the firmware left the engine's clocks off, because touching the engine then would hang the phone. **Done, works on the phone.**
3. `munchnfc` (`windows/munchnfc`) is a UMDF 2 client for NfcCx. This port has no Windows I2C or GPIO driver, so it maps the registers itself and polls the interrupt pin. No kernel helper is needed. **Done, works on the phone.**
4. Install both on the phone and try them. **Done (2026-12-29).** On webauthn.io, a FIDO2 security key with a PIN completed both registration and authentication over NFC. The chip therefore gets its radio clock without Android. Another device confirmed that the key holds the new credential. The key also works after one minute of sleep.
5. Test ordinary tags and longer sleep. **Partly done (2026-12-29).** Windows showed its setup notification for a pair of Bluetooth earphones as soon as their NFC tag touched the phone.

### The Windows driver

- `genii2c.c` holds the I2C and packet code and has no Windows dependencies. `test_genii2c.c` runs it against a simulated engine and chip.
- The driver sends no vendor commands. The chip keeps the radio settings that Android stored in it. NfcCx itself may still write standard NCI settings, and the driver asks it to skip those that already have the right value.
- It looks for ordinary tags. Card emulation and the secure element are off. NfcCx cannot turn off answering other phones completely, so the driver allows only the narrowest mode (active, NFC-A).
- The log is `C:\Windows\Temp\munchnfc.log`, or the LocalService account's temp folder if that one is not writable. It stops at 1 MB. It leaves out the contents and serial numbers of tags.
- The `Build munchnfc` workflow makes a test-signed package. Pre-releases and releases after v1.1.0 include it as `munchnfc-arm64.zip`. It needs firmware with the `MNFC0001` device, Windows test signing, and `munchnfc-test.cer` in the machine's Trusted Root and Trusted Publishers stores. Then run `pnputil /add-driver munchnfc.inf /install`.

### Unknown
- Other ordinary tags, such as NDEF stickers, and writing to tags. Only a FIDO2 key and an earphone pairing tag have been tried.
- Sleep longer than one minute.
- Reading range. The key has to be lined up carefully with the antenna. Windows plays its *NFP Connection* sound when it detects the key: move the key until you hear it, then hold still until the sign-in finishes. The phone's own speaker does not work in Windows, so this needs other audio, such as Bluetooth. This has not been compared with Android.
- Contactless payments need the secure element and wallet support. This investigation covers NFC tags.

## Fingerprint

See the dedicated [fingerprint reader investigation](fingerprint-investigation.md).
