# Hibernation and deep sleep investigation (munch)

**English** | [简体中文](hibernation-investigation.zh-CN.md)

Notes from 2026-12-29 and 2026-12-30, from crash dumps, the Windows event log and phone tests. Kernel offsets are for `ntoskrnl.exe` 26100.1742 (ARM64).

| Question | Answer |
| :--- | :--- |
| Does hibernation work? | Yes, with crash dumps turned off (2026-12-30). The phone stays off and the open session comes back |
| Early crash, `0x101` | Fixed: the firmware had no FACS table |
| Crash at power-off, `0xA0` | Not fixed, but it comes after the session is saved: the secure firmware refuses a call that it lists as supported |
| Deeper sleep | Needs a real power driver (PEP), not a small ACPI change |

To keep Windows from hibernating by itself on battery, see [Sleep on battery](windows-hardware-notes.md#sleep-on-battery).

## The early crash: `CLOCK_WATCHDOG_TIMEOUT` (0x101), fixed

Three hibernations on 2026-12-28 and 2026-12-29 crashed, on cores 7, 4 and 5. All three dumps show the same calls on the stuck core:

`nt+0x2d41f0` → `nt+0xa6a440` → `nt+0x6c5fb8` → `nt+0xa70de8`

The last function reads the FACS address from the FADT, maps 64 bytes there and reads the hardware signature. munch had no FACS, so the address was 0. The full dump shows physical page 0 mapped for this. Reading it appears to hang the core.

The fix is [`Facs.dsl`](../Platform/Xiaomi/sm8250/AcpiTables/munch/Facs.dsl) and one line in `munch.fdf.inc`. EDK2 puts the table below 4 GB and fills in the FADT. The hardware signature must stay the same on every boot, so the table is constant.

## The crash at power-off: `INTERNAL_POWER_ERROR` (0xA0), open

With the FACS table, hibernation gets further. The dump from 2026-12-29 has these parameters:

`0xAA64, 0x8003, 0x84000013, 0xFFFFFFFFFFFFFFFF`

This is PSCI `MEM_PROTECT` returning -1 (not supported), the same refused call as at [shutdown](touch-usb-investigation.md#internal_power_error-0xa0-two-different-causes-2026-12-28). In the kernel code it comes after the image-writing steps have reported success, just before power-off.

A test driver asked the secure firmware directly, before Windows started:

| PSCI call | Over SMC (what Windows uses) | Over HVC |
| :--- | :--- | :--- |
| `VERSION` | 1.1 | The phone hangs |
| `FEATURES` for CPU on/off/suspend, system off/reset | Supported | Not reached |
| `FEATURES` for `MEM_PROTECT` | 0 (supported) | Not reached |
| `MEM_PROTECT(0)` | -1 (not supported) | Not reached |

- The secure firmware contradicts itself. It is signed by Qualcomm, so this port cannot change it.
- Do not set the HVC bit in the FADT's ARM boot flags. Windows would then use HVC for all PSCI calls.
- Windows makes the call only if a flag set at boot (`nt+0xc56f94`) is 1. Patching that would depend on the Windows version and is not recommended.

The test driver is on the branch `test/munch-psci-hvc`. It hangs the phone before Windows starts, so do not merge or install it.

### Two ways around the call

Found on 2026-12-30 by reading the kernel code. Neither patches Windows or changes the firmware.

**Restart instead of powering off (hibernation only).** Windows reads the value `PowerPolicySimulate` under `HKLM\SYSTEM\CurrentControlSet\Control\Session Manager` when it starts and keeps it at `nt+0xd7e4ec`. With bit 12 (`0x1000`) set, this happens once the image is written:

1. The sleep handler (`nt+0xa67c1c`) either restarts at once, or skips `MEM_PROTECT` and returns `0xC00000C0`.
2. In the second case its caller (`nt+0xa723fc`) checks for exactly that value and restarts.

The phone then restarts and resumes, but does not stay off. This was useful for testing. Normal use does not need it. The setting is not documented by Microsoft. It does not help with shutdown, which makes the call on another path (`nt+0xa6a1f0`).

**A small driver (hibernation and shutdown).** Just before `MEM_PROTECT`, both paths call every function in a list (`nt+0xa6a160`). A kernel driver can add one with `ZwPowerInformation`, information level 39, 24 bytes of input: a function called while the hibernation image is prepared, a function called before power-off, and a context pointer. Both functions are called without a NULL check. The level is `PowerShutdownNotification` in the Windows headers; the input is not documented. The second function could turn the phone off or restart it, so Windows would never reach `MEM_PROTECT`. That should also remove the blue screen on Restart and let crash dumps stay on. From the kernel code (2026-12-30):

- **Data is safe at that point.** On shutdown and restart, the function runs after Windows has written the registry, told the storage drivers to shut down (`IRP_MJ_SHUTDOWN`), waited for the cache writer, and asked every device to turn off and waited for the answers (`nt+0x2cd158`). On hibernation it runs only if the image was written without an error. The next step is `MEM_PROTECT`, then power-off.
- **`MEM_PROTECT` has one wrapper** (`nt+0xa637f0`), called only from these two paths. `HalReturnToFirmware` (1 is power off, 3 is restart) does not go through it. The restart setting above already uses it at almost the same point, and that worked on the phone.
- **The function is not told whether it is a restart.** A device driver can ask for that earlier, with `WdfDeviceGetSystemPowerAction` when its device is turned off.

[`munchpower`](../windows/munchpower) is a first version that only takes notes: it records what it would have done, and Windows adds the record to the crash dump. It has not run on the phone yet. `tools/munch-power-record.py` prints the record.

## Resuming, works

| Test | Error on the next start |
| :--- | :--- |
| Before the FACS fix (2026-12-29) | `0xC000007B` |
| With the fix, crash dumps off | `0xC0000225` |
| With the fix, crash dumps on | `0xC0000001` |
| With the fix and the restart setting (2026-12-30) | `0xC0000225` |
| With the SMBIOS table too (2026-12-30) | None: Windows resumed |
| With the SMBIOS table, no restart setting, crash dumps off (2026-12-30) | None: the phone stayed off, then Windows resumed |

The fourth test used the [restart setting](#two-ways-around-the-call). The phone restarted by itself and the log has no crash report, so the setting works and avoids the 0xA0 crash. Windows still did not resume, so resuming had a problem of its own. `0xC0000225` means "not found". What was missing is the firmware's SMBIOS table.

**How it was found (2026-12-30).** Windows logs only the status, but the resume loader also has a number for each step. With option `0x15000081` (`logcontrol`) set to `0x30` on the resume entry, it prints that number. A video of the screen shows, for about a second before the Windows logo covers it:

`Boot Diag Error. Code: 0x4060000a Status: 0xc0000225`

In `winresume.efi` that is the step at `0x7b50`. It looks for the SMBIOS 3 table, then the older one, and stops if the firmware has neither.

**Why there was no table.** `SmbiosDxe` publishes one only after another driver adds data. `PlatformSmbiosDxe` does that, but it waits for the kernel FDT protocol. The driver that provides it, `KernelFdtDxe`, was turned off on 2026-08-18 together with the SimpleInit menu (e11af5d).

**The fix.** `KernelFdtDxe` is on again in `sm8250.fdf`, without SimpleInit (1e13bca). With that build the phone hibernated, restarted and came back in 47 seconds. A video shows the same PowerShell window with the `shutdown /h` line in it, and the window behind it. Windows also sees the phone's model and serial number from SMBIOS, which it did not before, and may treat that as a hardware change.

**Staying off.** With the restart setting removed and crash dumps off, the phone hibernated, stayed off until it was turned on, and resumed. Windows logged boot type `0x2` twice in that session, with no crash report. The 0xA0 crash probably still happens, but the image is already written by then. To turn crash dumps off, run this in an elevated Command Prompt and restart:

```
reg add "HKLM\SYSTEM\CurrentControlSet\Control\CrashControl" /v CrashDumpEnabled /t REG_DWORD /d 0 /f
```

Windows then saves no dump for any other crash. Note the old value first, so you can set it back.

**Shut down with Fast Startup (2026-12-30).** Fast Startup saves part of Windows to the hibernation file, so Shut down goes the same way as hibernating. Restart does not use it, and still ends in a blue screen.

| Crash dumps | Next start after Shut down |
| :--- | :--- |
| Kernel dump | Fresh start (boot type `0x0`), an error line behind the Windows logo, `0xA0` with first parameter `0xAA64` in the log, and a new dump |
| Off | Fast Startup worked (boot type `0x1`), no crash report |

Writing the dump probably spoils the saved image. No blue screen was visible at Shut down. With dumps off, the log cannot show whether the crash still happens. The error line is visible only with the `codes` option on.

**After resuming,** Wi-Fi, Bluetooth, USB, NFC and touch all work (2026-12-30).

**Not tested yet:**

- Windows hibernating by itself on battery.
- Hibernating with a lot of memory in use, or many times in a row.
- Hibernating, not shutting down, with the SMBIOS fix and crash dumps on. Expect to lose the session.

To repeat the test with the restart setting:

1. In an elevated Command Prompt, run [`munch-hibernate-test.cmd on`](../tools/windows/munch-hibernate-test.cmd) and restart Windows once.
2. Save your work, leave Notepad open with some text and run `shutdown /h`. The phone should restart by itself.
3. Do not start Android in between: changing the Windows partition before Windows resumes can damage files.
4. To see the step number, run `munch-hibernate-test.cmd codes` before hibernating and film the screen from the restart until Windows appears. `nocodes` undoes it.
5. Run `munch-hibernate-test.cmd result`. Boot type `0x2` in event 27 is a resume. `munch-hibernate-test.cmd collect` saves the resume loader and settings in a zip file.
6. To undo the restart setting, run `munch-hibernate-test.cmd off` and restart.

## Deeper sleep, not available

- Sleep is light standby. It used about 1 W in two measurements of 32 minutes.
- The cores have their own idle states. The states for the whole chip are off, because the inherited value was for another chip (SM7325).
- The phone's device tree has one deeper state, `0x4100C244`. Linux prepares for it by sending sleep and wake votes to the power controller (RPMh RSC) and setting up wake-up interrupts and a timer in the PDC.
- On Windows that is the job of Qualcomm's PEP. This port has only a placeholder. Turning on the state alone would probably leave the phone unable to wake up.
- Not measured: `munchfts` checks the touch chip every 8 ms, also in standby. To see what that costs, compare 30 minutes of sleep on battery with the touch device on and off.

## Testing hibernation

- On the screen, a crash looks the same as a normal power-off: black, then off.
- Turn crash dumps off, see [Resuming](#resuming-works). Turn them on only to investigate a crash: with dumps off, the event log has no crash code.
- Save your work, leave Notepad open with some text, run `shutdown /h`, and wait 3 minutes before turning the phone on.
- If Notepad is still open with the text, hibernation worked. If not, look in the System log:

| Event | Meaning |
| :--- | :--- |
| Kernel-Boot 27 | Boot type `0x0` is a fresh start, `0x2` is a resume |
| Kernel-Boot 16 | Resuming failed, with the error code |
| Kernel-Power 41 | Unclean stop. The details can include the crash code |
| WER-SystemErrorReporting 1001 | Crash code, parameters and dump file |

Dumps contain parts of memory. Do not publish them.
