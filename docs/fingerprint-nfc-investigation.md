# Fingerprint and NFC investigation (munch)

Desk research, 2026-12-28. Nothing here has been tried on a phone yet.

| | Can we write our own driver? | Verdict |
| :--- | :--- | :--- |
| **NFC** | Yes, a small one. Microsoft's NFC layer does most of the work | Looks feasible, worth trying |
| **Fingerprint** | Possible in principle, but it needs reverse engineering of closed code | Not supported, not planned |

## NFC

### What is known
- Wiring, from [`xiaomi-sm8250-common.dtsi`](https://github.com/LineageOS/android_kernel_xiaomi_sm8250/blob/lineage-24.0/arch/arm64/boot/dts/vendor/qcom/xiaomi-sm8250-common.dtsi), which munch includes:

  | Signal | Where |
  | :--- | :--- |
  | Bus | I2C, QUP wrapper 0, serial engine 1 (`0x984000`), up to 1 MHz |
  | Address | `0x28` |
  | SDA / SCL | GPIO 4 / 5, function `qup1` |
  | Interrupt | GPIO 111 |
  | Enable (VEN) | GPIO 83 |
  | Firmware download | GPIO 110 (keep low) |
  | Clock request | GPIO 7 |

- The chip is an NXP controller that speaks the standard NCI protocol (`qcom,nq-nci`). The exact model is unknown; the kernel driver reads it at start.
- Android's normal kernel drives this bus directly, so reading tags should not need the secure world.
- LineageOS marks all three munch variants, India included, as having NFC.
- Microsoft's NFC class extension (NfcCx) implements NCI, tag types and the Windows NFC interfaces. `NfcCx0102` is registered in the Windows installed on the test phone. A driver only has to carry NCI packets to and from the chip. Microsoft has a [sample](https://github.com/microsoft/Windows-driver-samples/tree/main/nfc/NfcCxSample).
- Touch already uses the same QUP wrapper (serial engine 4), so the clock setup and register code in `MunchTouchDxe` and `munchfts` can be reused.

### Plan
1. **Firmware probe:** enable the serial engine 1 clock, set the pins, pulse VEN, send NCI `CORE_RESET` (`20 00 01 01`) and look for a reply. This settles whether it can work.
2. **ACPI:** a device node with the serial engine's registers and the GPIO pages.
3. **Windows driver:** an NfcCx client. NfcCx requires UMDF 2, and there is no Windows I2C or GPIO driver on this phone. So the driver must map the registers itself (UMDF direct hardware access), or use a small kernel helper. Poll the interrupt pin first, as `munchfts` does.

### Unknown
- Whether the bootloader loads I2C firmware into serial engine 1, and leaves it open to the normal world.
- Whether the chip gets its supply and reference clock without Android. The device tree lists no regulator for it.
- Sleep and resume.
- Contactless payment is out of scope: it needs the secure element and wallet support.

## Fingerprint

### What is known
- Munch has either an FPC or a Goodix sensor; the [device tree](https://github.com/LineageOS/android_kernel_xiaomi_sm8250/blob/lineage-24.0/arch/arm64/boot/dts/vendor/qcom/munch-sm8250.dtsi) lists both. It gives reset (GPIO 24), interrupt (GPIO 23) and power (`L13A` 3.0 V for Goodix, `L5C` 1.8 V for FPC), but no data bus.
- The [FPC kernel driver](https://github.com/LineageOS/android_kernel_xiaomi_sm8250/blob/lineage-24.0/drivers/input/fingerprint/fpc/fpc1020_tee.c) sends no commands to the sensor. A signed vendor app in the secure world (TrustZone) most likely does the reading and matching.

### Route A: talk to the vendor app
- This has been done on Linux: [linux-qseecom-mobile](https://github.com/nyl/linux-qseecom-mobile) describes enrolling and matching on a Fairphone 4 through its own secure app. That phone has a Chipone sensor, so its commands do not fit munch.
- Qualcomm's Windows drivers for the Snapdragon 865 include a secure-world driver (`QcTrEE8250`) with a biometric app, in [windows_silicon_qcom_kona](https://github.com/WOA-Project/windows_silicon_qcom_kona). That app is for Qualcomm's own design, not for munch's sensors. Whether the driver runs on munch is untested.
- What we would have to build:
  1. A Windows driver that loads the phone's secure app and exchanges messages with it, including the file requests the app sends back.
  2. The private command set of the FPC **and** the Goodix app, worked out from Xiaomi's closed libraries. No public documentation was found.
  3. The key exchange with the phone's Keymaster app, and a way to enroll without Android's Gatekeeper token. The Fairphone relied on a test setting in its app; munch's may have none.
  4. A Windows Hello biometric driver on top.
- The secure apps belong to FPC, Goodix and Xiaomi and cannot be shipped here. Each user would copy them from their own phone.

### Route B: read the sensor directly
- On a Xiaomi Mi Note 2, [one developer](https://emainline.gitlab.io/2021/12/12/fingerprint_P1.html) read the chip ID by driving the pins by hand; using the secured SPI controller froze the phone. That proves contact, not usable fingerprints.
- On munch the data pins are not in the device tree, and touching secured ones may crash the phone. We would also need our own image capture and matching, with weaker security than Android's.

### Other ports
Surface Duo [1](https://github.com/WOA-Project/SurfaceDuo-Guides/blob/main/Status-SurfaceDuo1.md) and [2](https://github.com/WOA-Project/SurfaceDuo-Guides/blob/main/Status-SurfaceDuo2.md) list fingerprint as not working. Duo 2 also lists NFC as not working because it needs a secure app there; munch's NFC is wired differently, so that does not carry over.
