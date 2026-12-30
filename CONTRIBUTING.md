# Contributing

Thanks for looking. This port only has one tested phone, so reports and small fixes are both valuable.

## Easiest ways to help
* Run a build on your own POCO F4 / Redmi K40S and file a **device test report** (Issues > New issue).
* Pick an issue labelled `help wanted` or `good first issue`.
* Improve the docs: anything that confused you while installing is a good wiki fix.

## How the project is built and tested
* **No local toolchain needed.** The `build-munch.yml` GitHub Actions workflow builds the firmware; push a branch and run it (`gh workflow run build-munch.yml --ref <branch>`), then download the `uefi-installer-munch.zip` artifact. After a change to an `.asl` file, run *Build munch DSDT.aml* and commit its output (`DSDT.aml` is committed).
* **Test with the A/B slot setup.** Android stays in slot A, UEFI goes in slot B, so a bad build can always be recovered: hold Power + Volume Down into fastboot and `fastboot set_active a`. See the [installation guide](https://github.com/0xSelenicDove/edk2-msm-munch/wiki/Installation) and `tools/munch-switch-os.sh`.
* **Use the installer ZIP**, never the plain `boot-munch.img` (wrong boot header version).

## Releases
* **Pre-release**, `munch-pre-<date>-<commit>` (for example `munch-pre-20261228-39c7b33`): made automatically when a change to the firmware or to a Windows driver in the release lands on `master`. Changes to docs or `.github/` alone do not make one.
  * It holds the firmware and every driver we may share: `munchfts` (touch), `munchuart` (Bluetooth serial port) and `munchnfc` (NFC). To add one, see `tools/package-drivers.sh`, `tools/release-notes.sh` and `build-munch.yml`. Qualcomm's drivers must not be included.
* **Release**, `munch-v<version>` (for example `munch-v1.0.0`): a pre-release that was tested on a phone, published by hand with the same files. woa-installer downloads the newest of these.
  * Run `gh workflow run release-munch.yml -f prerelease=munch-pre-20261228-39c7b33 -f change=fix`, or use *Release Munch UEFI* in the Actions tab. It works out the next version number from `change`:
    * `fix`: bug fixes only, no feature change. Adds 0.0.1 (1.2.3 becomes 1.2.4).
    * `feature`: any feature change. Adds 0.1.0 and resets the last number (1.2.3 becomes 1.3.0).
    * `huge`: a huge change. Adds 1.0.0 and resets the other two (1.2.3 becomes 2.0.0).

## Where things live
* `Platform/Xiaomi/sm8250/Drivers/Munch*Dxe` are the small firmware drivers (USB, touch, buttons, OTG, clock, Wi-Fi/PCIe).
* `Platform/Xiaomi/sm8250/AcpiTables` is the ACPI for Windows; `windows/munchfts` is the touch driver; `windows/munchpeek` and `windows/munchload` are only for diagnosing Wi-Fi; `tools/windows` has Windows-side helper scripts.
* `docs/` has investigation notes (what was tried, what the hardware does).

## Pull requests
Keep them small and say what you tested on the device (build, what you saw). Please do not change the memory map without testing on hardware: bad maps freeze Windows at the spinner.
