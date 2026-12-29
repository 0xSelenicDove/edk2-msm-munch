# PCIe / Wi-Fi bring-up experiment (MunchPcieDxe)

**English** | [简体中文](pcie-wifi-experiment.zh-CN.md)

The first test ran entirely in firmware. It powered the QCA6390 Wi-Fi/Bluetooth chip, trained the link on PCIe root complex 0 and read endpoint ID `17CB:1101` on the phone (2026-11-19, CI `bc56775`). Register sources are in the local, git-excluded file `.dl/notes/wifi.md`.

## What the driver does (`Platform/Xiaomi/sm8250/Drivers/MunchPcieDxe`)

This test build ran at ReadyToBoot, like the touch driver. After each step it displayed the result and wrote it to `\munch-pcie.log` on the ESP. It held the boot screen for 20 s.

1. Maps `0x01C00000+0x10000` (PARF/PHY) and `0x60000000+64 MB` (DBI, iATU, config/MEM windows)
   through the GCD (the munch memory map is not touched).
2. RPMh: `ldoa5` 0.88 V, `ldoa9` 1.2 V (PHY), `smpa6` 0.95 V, `smpa4` 1.8 V, `smpa5` 1.9 V,
   `smpc8` 1.35 V (chip), BCM votes `CN0`, `SN6`, `SN9`, `SN12` (config NoC, PCIe slave and
   master paths). Dumps every cmd-db name to the log file.
3. `WLAN_EN` (GPIO 20) high, PERST# (GPIO 79) held low, CLKREQ# (80) to `pci_e0`.
4. GDSC `pcie_0_gdsc`, GCC clocks (aux, refgen 100 MHz, slv/mstr axi, cfg ahb, slv q2a, phy aux,
   `wifi_clkref_en`, TBUs), BCR pulses. **Clock status is checked before the first PARF access.**
5. PARF init, QMP PHY table from the downstream DT (99 writes), wait for PLL lock, pipe clock.
6. 100 ms, release PERST#, 100 ms, DBI root-port setup, LTSSM enable, poll DLLLA for 1 s.
7. iATU region 0 (CFG0 -> `0x60100000`, target 01:00.0) and region 1 (MEM `0x60300000`..`0x63FFFFFF`),
   read config space of 01:00.0.

`MunchBtDxe` owns `BT_EN` (GPIO 21). Both drivers request the same voltages on the same rails. Test the drivers one at a time on the first run so their output stays readable.

## Reading the result

| Last line on screen / in the log | Meaning |
|---|---|
| `MunchPcie: QCA6390 FOUND` | Done. Next: MCFG + `PCI0` in the DSDT, then the Windows driver. |
| `01:00.0 vendor/device ffffffff` | Link is up but config reads fail: check the iATU region 0 programming (CFG0 vs CFG1, target). |
| `link DOWN` + ltssm state | Link training failed. State `00` = detect: no endpoint seen (chip not powered / WLAN_EN / PERST / refclk). Stuck in polling/config states: PHY table or lane setup. |
| `phy NOT ready` | PLL did not lock: refgen/aux clocks or the PHY rails. |
| `clk ... stuck off` / `gdsc did NOT power on` | Power/bus vote problem: look at the BCM lines (`not in cmd-db` means the name is wrong; the log file lists all names). |
| screen freezes after step N | A bus hang on the first access of that step. The log file has everything up to the start of step N. |

## Things the first run will settle

* the `bcm` names/levels that are actually required (cmd-db dump in the log file);
* whether the delays (100 ms after WLAN_EN and after PERST#) are enough;
* the PCI subsystem ID of munch's module (goes into the Windows INF);
* whether SMMU/MSI/IORT need work (not exercised here).

## Not done yet

At that point, the ACPI work (MCFG, a `PCI0` node without `_DEP`, and the MADT MSI frame check), I/O window, ASPM policy and Windows driver installation were still open. The debug build still paused for 20 s at boot.

## Result (run 2, commit bc56775, saved log `.dl/pcie-ci2/run2.log`)

* Run 1 (commit 4cf7f66) stopped at "phy NOT ready (status 0x69)": rails, BCM votes, GDSC, clocks and
  PARF access were all fine, but the QMP PLL never locked.
* **Fix: enable the pipe clock branch (GCC vote bit 4) before applying the PHY table**, as mainline does.
  Variant A of the start ladder then reports READY at once (status 0xA6, bit 6 clear). B and C were not needed.
* Link: LTSSM 00 -> 0x11 (L0) within 1 ms of enabling it, `link UP`, **Gen2 x1** (LNKCAP says Gen3 capable;
  the speed was not pushed up). DLLLA set, `lnksta B0120008`.
* Endpoint 01:00.0: vendor/device **17CB:1101**, **subsystem 17CB:0108** (this is in the arm64
  `qcwlan6800sc8180.inf` hardware ID list, so no INF edit should be needed), class 02:80:00 (network,
  other), rev 01, BAR0 = 64-bit memory (unassigned, Windows/ACPI will place it in `0x60300000..0x63FFFFFF`).
* cmd-db has 135 entries; the full list is in the log file (BCM names CN0/SN6/SN9/SN12 and the VRM names
  used all exist). `qphy.lvl`, `cx.lvl` etc. exist as ARC resources but were not needed.
* The firmware left the chip powered and the link up. Windows booted normally.

## Next

1. Remove the ladder (keep variant A), drop the 20 s hold and the verbose output (touch-driver style).
2. ACPI: MCFG (`0x60000000`, seg 0, bus 0-1) + `PCI0` node (`PNP0A08`, no `_DEP`, no power resources,
   `_OSC` denying ASPM), IO window, check the MADT MSI frame range vs the SPIs RC0 uses.
3. Windows: install `qcwlan6800sc8180` (Windows Update / WOA-Project Qualcomm-Reference-Drivers 8180_CLS);
   check whether it starts without the PEP; look at DMA/SMMU (IORT) if it does not.

## Windows side (2026-11-19, CI 406018e and 55b8ec1)

* **ACPI/enumeration works.** MCFG + `PCI0` (no `_DEP`) make Windows start `ACPI\PNP0A08`; with the root
  port BARs disabled via ELBI CS2 (`ELBI+0xA4`, BAR regs = size masks, write 0) the root port
  (17CB:010B) starts and Windows enumerates `PCI\VEN_17CB&DEV_1101&SUBSYS_010817CB&REV_01`.
  Before the CS2 fix the root port failed with CM_PROB_NORMAL_CONFLICT (0xC0000018).
* **ECAM safety:** PARF ECAM base 0x380 + two blocker windows (0x360-0x378 and 0x398-0x3B0, `SYS_CTRL`
  bits 26 and 30) make every address Windows probes while enumerating return FFFFFFFF; no hangs. The
  unrolled iATU registers (0x60001000) sit inside the root-bus blocker, so program the iATU first.
* **MMIO works.** Firmware probe: BAR0 is 1 MB 64-bit; placed at 0x60400000 the MHI registers read real
  values (MHIREGLEN 0x100, MHICFG 0x00800080, CHDBOFF 0x300; MHIVER slot reads DEADBEEF = chip not
  booted yet). So the iATU MEM window and the link are fine.
* **Driver `qcwlan6800sc8180` (WOA-Project Qualcomm-Reference-Drivers 8180_CLS, proprietary, not in repo):**
  * 1.0.1860 (200.0.80.0, 2022): binds, loads, `StartDevice` fails (Problem 10, 0xC0000001); the driver
    logs NDIS event 5006 "The version number is incorrect for this driver".
  * 1.0.2140 (200.0.112.0) and 1.0.2160 (200.0.117.0): bugcheck 0x7E / 0x50, access violation inside
    `qcwlan.sys` at RVA 0x1b6580 (first instruction of the BAR window-select helper called from
    `read32`, i.e. a read of the driver's global context pointer), reached from `+0x1b64e8` and
    `+0x1b35a4` (a 256 KB table fill in a function at `+0x1b3370`). Looks like a register read from a
    worker thread after the device start already failed (global context gone), not a bad BAR.
  * Same early failure in all builds is likely: something in start-up rejects the chip/platform
    (version check) before the crash. The SoC HW version (BAR+0x224) is read by `+0x1ad970`
    and stored at ctx+0xca10/0xca14; the code that rejects it was not found.
* **Reading crash dumps without Windows:** with CrashDumpEnabled=3 the small dump stays at offset 0
  of `pagefile.sys` until the next Windows boot (`PAGEDU64`). `.dl/wlan-drv/parse_dump.py` parses it
  (triage header offsets are absolute; driver list stride 0x90, DllBase at +0x38; name pool 8-byte
  aligned). Disassemble the driver with Apple `objdump -d` (coff-arm64).
* **Chip identity (firmware probe, 65963b7):** `SOC_HW_VERSION` (BAR+0x224) = `0x400A0200`, i.e.
  major 2 / minor 0 = QCA6390 v2.0, the version `wlanfw20.mbn` targets. `PCIE_SOC_GLOBAL_RESET`
  (0x3008) = 4, BAR window select (0x310C) = 0x40000000 (window enabled, window 0). Endpoint config
  space is normal: PM cap @40, MSI cap @50 (32 vectors, 32-bit address, per-vector mask), PCIe cap @70
  (Gen2 x1, ASPM L0s+L1 supported, ASPM control off), extended caps AER (0x100), 0x19 (0x148), 0x17
  (0x158). Subsystem 17CB:0108, class 02:80, rev 01. The same 5006 ("version number is incorrect")
  event is logged by 1.0.2140 right before its crash, so all builds reject something at start-up.
* **Firmware leftovers can stall the Windows boot.** The BAR probe leaves BAR0 assigned and memory +
  bus-master enabled on the endpoint; Windows then hung at the spinner forever (and once before on a
  first boot). The build without the probe (406018e) booted every time. The probe is now behind
  `MUNCH_PCIE_BAR_PROBE` (off) and restores BAR0/command when enabled. Keep the endpoint exactly as
  found (decode off, BAR 0) when handing over to Windows.
* **Windows disables a driver after it blames it for a crash**: `Services\qcwlan\Start` was already 4.
  A crash during install can also leave a truncated `drivers\qcwlan6800sc81.sys` (2 MB) that NTFS-3G
  cannot remove (I/O error).
* **Open:** why start-up rejects the chip; candidates are the chip version (read BAR+0x224 and the
  window-based registers from firmware and compare with ath11k's QCA6390 table), missing platform
  data the Qualcomm laptops provide (ACPI companion device / `_DSD` under RP1, PEP-provided
  resources), or WDI/NDIS expectations of this Windows build.

## Wi-Fi driver, round 3 (companion node, driver-store damage)

* **ACPI companion works but changes nothing.** `RP1.WLN0` (`_ADR 0`, no `_DEP`) attaches
  (`DEVPKEY_Device_BiosDeviceName = \_SB.PCI0.RP1.WLN0`, location path includes the ACPI node). The
  driver has no ACPI property reads (strings: registry keys only), and 1.0.2000 still crashes with the
  companion present.
* **Crash is common to every build from 1.0.2000 (July 2023) to 1.0.2160**: access violation at
  `qcwlan.sys` RVA 0x1b5018 (2000) / 0x1b6580 (2140, 2160), always the load of `[global + 0xa7c4]` in the
  chip register read helper (BAR window select at BAR+0x310C, ath11k-style). The global context
  pointer is **set inside `MiniportInitializeEx`** after the adapter allocation (RVA 0x2c594 in 2160)
  and **cleared in the halt/teardown path** (0x2a8f0). So a later initialization step fails, teardown
  runs, and a worker thread still reads registers. NDIS logs event 5006 ("version number is incorrect",
  `NDIS_STATUS_BAD_VERSION`) for the failed initialize. The failing step was not identified (the
  status is not built in the driver; it comes back from a lower layer).
* **Do not run `fsck.ntfs -d` / `ntfsfix -d` after every blue screen.** It clears the NTFS `$LogFile`,
  discarding Windows' last uncommitted metadata. After several crashed installs this left: a driver
  package registered in the DRIVERS hive with an empty `DriverStore\FileRepository` folder
  (`pnputil /add-driver` then fails with "The system cannot find the file specified"), a package on disk
  without a registry entry, files that Windows had copied rolled back, `Get-WindowsDriver` reporting
  "configuration registry database is corrupt", and a dirty DRIVERS hive (sequence numbers 63/62).
  Repair that worked: set the hive's secondary sequence number equal to the primary and fix the header
  checksum (2 bytes), keeping the original. Prefer read-only mounts (`mount.ntfs -o ro`) for reading
  logs/dumps; only mount read-write when files must be written.
* **State left in Windows (slot B):** driver packages `qcwlan6800sc8180.inf_arm64_3de23d1344b59ad5`
  (2140 files) and `..._66e78231ad6de634` (empty) in the driver store, `C:\munch-wlan*`
  folders, CrashControl = small dump / no auto-reboot, SYSTEM and DRIVERS hives dirty after the last
  crash (Windows replays its logs at the next boot).

## Wi-Fi driver, round 4: the chip cannot read RAM

* **The driver logs in plain text to ETW** without any registry change: provider
  `{bb6f5b93-635c-47be-816f-e895e77064a8}`, all keywords, level 0xff. Start a `logman` session, then
  `pnputil /restart-device` the adapter. This works for 1.0.1700; other builds were not tried.
* **1.0.1700 installs and fails with code 10.** BAR0 access, the hardware version (2.0) and 16 MSI messages
  are fine. All three attempts then stop at `MHIDownloadSBL: ERROR - image transfer failed`,
  `ERROR_DBG1 0xffe34000` (the image's address in ordinary RAM), `ERROR_DBG3 0x40000`.
* **Likely cause (not proven when this was written):** nothing programmed the PARF BDF -> stream ID table or the
  apps SMMU. The phone's device tree maps 00:00.0 to stream 0x1C00 and 01:00.0 to 0x1C01, and we ship no IORT.
* `MunchPcieSmmu.c` fills the table and gives those two streams a bypass entry. The chip can then reach all
  memory: fine for bring-up, but a release needs a real mapping (IORT plus Windows DMA remapping, or similar).
* **Result of the first version (9611d52):** S2CR "bypass" reads back as "fault", so the context bank workaround
  is in use. The download still fails, but differently: `ERROR_DBG1`/`DBG3` are 0 and it stops after 233 ms.
* **Next attempt:** make the untranslated accesses write-back cacheable (`SCTLR` 0x0A1F0000), as Qualcomm's
  Android driver does for `dma-coherent` devices. Assumption being tested: the chip was reading stale RAM.
* **Result of the cacheable version (3998534):** accepted by the SMMU, but the failure is identical. Stale RAM is
  not the cause, or not the only one.

## Firmware load self-test (`MunchPcieSelfTest.c`)

Does the BHI download from our firmware, without Windows. A diagnosis aid (`MUNCH_PCIE_LOAD_TEST`): set it to FALSE
for normal use. Results are in `\munch-pcie.log`. The chip is power-cycled and brought up again afterwards. The image
comes from the ESP (`\munch-repair\wlan-1700\wlanfw20.mbn`) and must not be committed.

The same change writes `PARF_SYS_CTRL` = 0x365E like Android. The old code cleared bit 7 instead of bit 29
(MAC_PHY_POWERDOWN_IN_P2_D_MUX_EN).

**First version (ad9f7d1), 512 KB each:** the Windows image, the Android image, an odd address and an image that was
only in the CPU caches all load in 329-339 ms without SMMU or AER errors. A blank image is refused with `EF128100`
after 170 ms. So memory access, cache coherency and the Windows image are fine, and `EF128100` means the chip read the
image but did not accept it. Not verified: whether the loaded code starts (the execution environment still read 0
after 100 ms).

A sixth case removed the chip's SMMU entry on purpose. That froze the phone until it was reset, so the case is gone.

**Windows with the same firmware minus the self-test (d247b82):** still code 10, `EF110000` after 232 ms, `DBG1`/`DBG3`
0. The `PARF_SYS_CTRL` fix did not help.

**What Windows does differently:** the driver announces 256 KB (`BHI_IMGSIZE` 0x40000), where Linux and this test
announced 512 KB, and it logs its buffer at 0xFFE34000. The image's boot-loader segments end at file offset 0x27470, so
256 KB may still be enough.

**Second version:** 512 KB and 256 KB, each at a low address and at 0xFFE34000, then a blank 256 KB image. After a good
download it waits up to 2 s for the execution environment to change.

* 256 KB fails at the low address: the size is the cause.
* Only 0xFFE34000 fails: that memory is the cause.
* All four load: the cause is something else the Windows driver does (reset sequence, MSI, power saving).

**Result of the second version (f66e984):** all four load in 339 ms, without SMMU or AER errors. The blank image is
refused after 170 ms with `EF128100` and its address and size in `DBG1`/`DBG3`. After a good download the execution
environment stays 0 for 2 s, so it is still unknown whether the loaded code starts.

Ruled out as the cause of the failure in Windows: image size, memory address, cache coherency, and a damaged firmware
file (Windows' `System32\drivers\wlanfw20.mbn` is identical to the tested one). The driver resets the chip about 20 ms
before the download, so its earlier register writes are unlikely to matter. PCI configuration (MSI, payload size) and
the host side survive that reset.

**MSI numbers do not match this link.** The MSI frame in `Silicon/Qualcomm/sm8250/AcpiTables/Madt` starts at INTID 832,
and the Windows driver logs `endpoint base data = 0x340` (832). Android's device tree reserves 800-831 for pcie0 (the
Wi-Fi link), 832-863 for pcie1 and 864-895 for pcie2, all with the same target address 0x17A10040. Not proven to
matter for the download.

**Third version:** 256 KB at 0xFFE34000 each time: MSI off, MSI from 832 (Windows), MSI from 800 (Android), MSI from 832
plus the largest shared payload size, and an image with one flipped byte. It logs which interrupts became pending in
the GIC, then turns MSI off, clears them and restores the payload size.

* An MSI case fails with `EF110000`: interrupts are the cause. If only 832 fails, the MADT base is wrong for pcie0.
* Only the larger payload fails: packet size is the cause.
* The damaged image gives `EF110000` with `DBG` 0: in Windows the chip receives wrong contents.
* None of these: look at the host side in Windows (configuration registers, memory attributes, `_CCA`).

**Result of the third version (8a51691):** with MSI on, the loaded code starts: the execution environment changes to 1
(SBL) at once, MHI status reads 0x101 and message 0 becomes pending in the GIC. This works with base 832 and with 800,
so the wrong base in the MADT does not block the download. With MSI off the code loads but never reports in. The root
port only supports 128-byte payloads, so the larger-payload case tested nothing. One wrong byte in a code segment gives
`EF0A0104` after 372 ms with `DBG1`/`DBG3` set, which is not the error Windows gets.

**What the Windows driver does before the download** (1.0.1700, disassembly plus the times in its trace): it clears the
MHI and BHIe registers, holds the SOC global reset for 50 ms, waits 20 ms, writes the MHI reset, and rings the doorbell
20 ms later. It never writes `BHI_INTVEC` and does not check that the boot ROM is ready (an execution environment of 0
looks the same either way). `DBG1`/`DBG3` normally repeat the image address and size, but read 0 in Windows. An early
doorbell could explain that, but the run without SMMU setup used the same driver and did show the address.

**Fourth version:** 256 KB at 0xFFE34000 with MSI on: the driver's own steps and waits, the same without the last wait,
a damaged file header, a damaged hash table header, and only the first 4 KB of the image. The image has no signature,
only SHA-256 hashes, so a wrong part should give an error of its own.

* The driver's steps fail with `EF110000`: the sequence or timing is the cause.
* Only the version without the wait does: the boot ROM is not ready when Windows rings the doorbell.
* A damaged image does: in Windows the chip reads wrong contents, and the case tells which part.

**Result of the fourth version (5332512):** the driver's own steps and waits work: loaded after 339 ms and started.
Without the last wait the chip does not answer within 1 s (error 0). The damaged file header is refused with
`EF0A0104` after 178 ms, the 4 KB image with `EF0A0125` after 177 ms. The damaged hash table byte is not checked: that
image loads and starts. No SMMU or AER errors. So `EF110000` with `DBG1` 0 has not been reproduced outside Windows, and
the driver's sequence, its timing and these kinds of wrong contents are ruled out.

**Fifth version:** one download with the driver's steps before the operating system starts, and one at the end of
`ExitBootServices`, after the other drivers' handlers. The second result is only shown on the screen for 10 seconds,
because files cannot be written any more. It also prints the PCIe power, clock and link state and checks the SMMU entry
first, and does not start the download if one of them is gone (that could freeze the phone).

* The second download fails with `EF110000`: something the firmware switches off at the handover is the cause.
* Both work: the cause is something Windows does later (PCIe settings, power management, memory access).

**Result of the fifth version (48e62ed):** the download also works at the end of `ExitBootServices` (loaded after
339 ms and started, no SMMU or AER errors). What our firmware switches off at the handover is not the cause. Windows
reports the same link settings as the firmware test: Gen2 x1, 128-byte payload, 512-byte read requests, ASPM off.

**Deep idle is not the cause either.** With Windows limited to the lightest CPU sleep state (C3 time 55 % -> 0 %) the
driver fails in the same way. It also busy-waits during the download, so the platform could not sleep then anyway.

**Next: measure inside Windows (`windows/munchpeek`).** A kernel driver, started by hand just before the
Wi-Fi device is restarted. It logs every change in the root port's configuration space, the PARF, the PCIe power and
clocks, the SMMU entry and its fault registers, compares RAM at 0xFFE34000 with the firmware file, and takes snapshots
of the chip's configuration space between the driver's attempts. It writes `C:\munch-peek\munch-peek.log`.

**First run of munchpeek.** During all three failing attempts RAM held the correct image (as the CPU sees it), power,
clocks and the SMMU entries did not change, the link stayed in L0 and neither side logged a PCIe error. One thing
differs from the firmware test: the chip's SMMU context bank already held a fault before the attempts began (FSR 2, a
read at 0xFB460000), and it stayed there. The firmware test ends with FSR 0 and clears old faults before each run.

**Idea (disproved below):** our SCTLR value has HUPCF = 0, so the SMMU may refuse every later access of the chip until that
fault is cleared. A version of munchpeek (a8b4fd5) cleared it once, before the Wi-Fi device was restarted, and logged whether
a new one appeared. Where the read at 0xFB460000 comes from is not known.

**Result: not the cause.** With the old fault cleared no new one appeared, and all three attempts failed as before
(`EF110000`, DBG1-3 = 0, 232 ms). The address of the old fault differs from boot to boot. The clearing is removed again.

**Next, two gaps in the comparison:**

* The self-test used its own settings: BAR0 at 0x60400000 and a differently set up root port. It now runs once with
  those and once with what munchpeek found in Windows: BAR0 at 0x63F00000, root port command 0x0407, subordinate bus 1,
  I/O window 0x00F0, prefetchable window 0x0001FFF1 and the common clock bit in the chip's link control.
* What the Windows driver tells the chip was only known from its code. munchpeek now reads the MHI and BHI registers
  (BAR0 + 0..0x2FF) 0.9 s and 1.5 s after the chip is switched on, between the attempts. The self-test logs the same
  registers.

**Result (ad18079): both gaps are closed, neither is the cause.** The firmware test loads in 339 ms with the settings of
Windows too. In Windows the chip holds the same image address, size and interrupt vector as in the test. After the
failure `BHI_STATUS` reads `FFFFFFFF` and the debug registers are 0, which may mean that the boot ROM crashed.

**What the test still did not do.** From the driver's code, its start-up sets the hot reset bit (0x1E402BC, bit 4), waits
100 ms, sets the MHI host reset bit (0x1E40270, bit 31) and resets the chip with both still set. Our test had an extra
reset in between that clears the first. The driver also sets four registers of the chip's PCIe PHY (0x1E0C0AC = 0x10,
0x1E0C628 = 0x02, 0x1E0C62C = 0x52, 0x1E0C634 = 0xFF, as Linux' ath11k does) and clears MHI register 0x74.

The self-test now runs three times per start: control, with that reset sequence, and with the PHY registers as well. It
logs the registers before and after. The test at the OS handover is off (`MUNCH_PCIE_HANDOVER_TEST`).

**Result (bac02b2): loads in all three runs.** Control, the driver's reset sequence, and the sequence with the PHY
registers (defaults 00, 00, 52, 19; the log confirms the new values) all take 339 ms. The driver's writes to the chip
are not the cause.

**Next: the same download inside Windows, without the Qualcomm driver.** `windows/munchload` runs the sequence of the
self-test's control case while the Wi-Fi device is disabled: with an uncached buffer, with a cached one, and with the
processor sleeping while it waits. If it loads, the cause is in how the Qualcomm driver works; if it fails, it is in the
state Windows puts the phone in. It checks power, link, SMMU and the root port first and stops if anything differs.

**Result (munchload, b7c7f57): the Qualcomm driver is not the cause.** With that driver switched off, our own download
inside Windows fails in the same way: `EF110000` after 232-233 ms, `BHI_STATUS` `FFFFFFFF`, debug registers 0, with
uncached and cached memory, busy waiting or sleeping. The image in memory is correct, there are no SMMU or PCIe errors,
and the firmware had loaded the same file three times in the same boot. Something in the state of the phone under
Windows breaks the download.

**Next: compare that state.** `MunchPowerDump.c` logs the PMIC's supplies and clock buffers, the requests stored in the
power controller's mailboxes, the PCIe clocks and the chip's pins. The self-test logs it (`munch-pcie.log`, lines
starting with `power`) and so does munchload (`munch-load.log`). If a supply of the chip is lower than MunchPcieDxe
asked for, munchload asks again and repeats the download once.

**Result (002be16): the supplies are not the cause.** All three downloads in Windows failed as before, and the firmware
had loaded the same file three times in the same boot. The supplies of the chip, its pins and the PCIe clocks read the
same on both sides. This is a snapshot from before the downloads: a short dip during one would not show.

**Next: the state of the chip.** Before munchload's test the chip was in D3, which the firmware test never tried.

* The self-test has two more runs: after one second in D3, and after switching the chip off and on with
  `MunchChipCycle.c` (WLAN_EN and PERST#, without resetting the controller).
* If all downloads fail in Windows, munchload does the same switching and tries again. It logs how the chip's
  configuration space differs from what Windows had left there. If that download works, it writes the settings of
  Windows back and tries once more.
* Loads after the switching: the chip was left in a bad state. Still fails: the cause is on the phone's side.

**Result (a7f67ce): D3 is not the cause, the switching did not work.** The firmware loads after a second in D3. Switching
the chip off and on failed in the firmware and in Windows with the same trace: the root port went on reporting an active
link (`B0110008`) while the chip was off, and the chip never answered again. The three normal downloads in Windows failed
as before.

**Second version of the switching.** It also pulses the resets of the PCIe controller and its PHY, as the bring-up does,
and writes the controller's settings back afterwards. munchload does it only if the self-test's fifth download loaded in
the same boot: the script looks for `self-test 5: LOADED` in `munch-pcie.log`. The meaning of the results is unchanged.

**Result (ddd1db6): the switching works, the download after it does not.** The link is back after 1 ms and the chip
answers, but test 5 is refused after 517 ms with a completion timeout in the chip (AER uncorrectable `00004000`): its
memory reads get no answer. munchload therefore skipped the switching in Windows; its three normal downloads failed as
before. Of everything the bring-up writes, the switching did not restore one thing on that path: the table from bus
address to stream ID (PARF + 0x2000). It is now saved, written back and checked, and the log says if it was lost.

**Result (22e779e): the chip's own state is not the cause.** The table really was lost in the reset; with it restored,
test 5 loads in the firmware. In Windows the switching works too, but the download after it still fails, and in a
different way: `EF128100` after 171 ms with the image's address and size, no AER errors. That is what a blank image
gives in the firmware (170 ms). The first three downloads of the same run still gave `EF110000` after 232 ms. That may
only be what a chip answers after earlier failures (not proven). If so, what was tried in Windows on a chip that had
already failed proves little, including the clearing of the old SMMU fault.

**Old fault again.** The chip's context bank holds a fault (FSR 2) in every Windows run where it was logged. With HUPCF
and CFRE both 0 in `SCTLR`, the SMMU may answer every later read with zeros while it is recorded. munchload now clears
it right after the switching, before the fourth download. If that loads, the fix belongs in `MunchPcieSmmu.c` (HUPCF),
and the source of the fault is still to be found.

**Result (14963de): the old SMMU fault is the cause of the failed downloads.** With the fault cleared after the
switching (FSR 2 -> 0), the fourth and fifth downloads load in Windows in 339 ms and the loaded code starts (execution
environment 1, MHI status 0x101), also with the PCI settings Windows had made. No new fault appeared. The run before,
the same without the clearing, failed. The Qualcomm driver still ended with code 10 when it was switched on afterwards;
its messages were not recorded, so the reason is not known.

**Lasting fix:** `SCTLR` = 0x0A1F0100. HUPCF (bit 8) makes the SMMU serve the chip while an earlier fault is still
recorded. Open: what causes the fault. It is a level 1 translation fault on a read, at another address in every boot,
although translation is off in that context bank.

**Result (c7edd85): not enough.** The SMMU accepts HUPCF (`SCTLR` reads 0A1F0100), but the Qualcomm driver still ends
with code 10 and `EF110000`. That trace starts long after the first attempts, which happen while Windows starts.

**Next suspect: addresses above 4 GB (not proven).** The phone has 12 GB of RAM, most of it above 4 GB. The chip's
context bank is a 32-bit one (`CBA2R.VA64` = 0), and only the low half of the fault address was ever logged. All of our
own downloads used buffers below 4 GB. The firmware now switches the bank to 64-bit addresses (`CBA2R` = 1, `TCR2` =
0x38002) and has two more downloads from a buffer above 4 GB:

* Test 6, 32-bit bank as before: refused with a fault (FSR 2) if the suspicion is right.
* Test 7, after switching the chip off and on, 64-bit bank: should load.
* Both load: addresses above 4 GB are not the problem. Both fail: the 64-bit setting is not enough.

**Result (6cfcf29).** With the 64-bit bank, Qualcomm driver 1.0.1700 started, listed networks and connected at 5 GHz using 802.11ax and WPA2-Enterprise. The link showed 573/573, web pages loaded, and Wi-Fi still worked after restarting both the adapter and the phone. UEFI had no free memory above 4 GB, so tests 6 and 7 could not run. The bank setting was the only functional change from the failing version. That makes address width the likely cause, though the direct comparison is still missing.

Still open:

* By default the driver uses its generic board file (`bdwlan.elf`, board ID 0xFF) and a generic MAC address. Android loads
  `qca6390/bd_l11r.elf` on this phone. Saved as `System32\drivers\bdwlan.eff`, the driver loads that file instead (seen
  in its trace), and the registry value `MacAddress` sets the phone's own address. The [hardware notes](windows-hardware-notes.md#wifi) have the setup steps.
* The bank has no translation, so the chip can reach all of the phone's memory. Fine for testing; revisit for a release.
* At this stage, throughput, sustained use, sleep, and Wi-Fi alongside Bluetooth had yet to be tested. A later test confirmed that Wi-Fi reconnects after a long sleep. See the [current hardware notes](windows-hardware-notes.md#wifi).

## Normal firmware

With `MUNCH_PCIE_LOAD_TEST` set to FALSE, normal boots skip the test downloads, screen output and 8-second pause. Firmware still writes the log to the ESP and keeps the chip off for 100 ms before powering it up, since the chip can still be running its previous firmware after a restart. `MUNCH_QUIET_BOOT` hides USB, OTG, clock and touch status messages. The boot menu hint and touch-driver and boot-manager errors still appear.
