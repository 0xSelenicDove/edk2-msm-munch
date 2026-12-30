# Hibernation and deep sleep investigation (munch)

**English** | [简体中文](hibernation-investigation.zh-CN.md)

Notes from 2026-12-29 and 2026-12-30, from crash dumps, the Windows event log and phone tests. Kernel offsets are for `ntoskrnl.exe` 26100.1742 (ARM64).

| Question | Answer |
| :--- | :--- |
| Does hibernation work? | No. The open session is lost |
| Early crash, `0x101` | Fixed: the firmware had no FACS table |
| Crash at power-off, `0xA0` | Open: the secure firmware refuses a call that it lists as supported |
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

## Resuming, not solved

| Test | Error on the next start |
| :--- | :--- |
| Before the FACS fix (2026-12-29) | `0xC000007B` |
| With the fix, crash dumps off | `0xC0000225` |
| With the fix, crash dumps on | `0xC0000001` |

It is not known whether the 0xA0 crash causes this or whether resuming has a problem of its own. That can only be tested once the power-off crash is gone.

## Deeper sleep, not available

- Sleep is light standby. It used about 1 W in two measurements of 32 minutes.
- The cores have their own idle states. The states for the whole chip are off, because the inherited value was for another chip (SM7325).
- The phone's device tree has one deeper state, `0x4100C244`. Linux prepares for it by sending sleep and wake votes to the power controller (RPMh RSC) and setting up wake-up interrupts and a timer in the PDC.
- On Windows that is the job of Qualcomm's PEP. This port has only a placeholder. Turning on the state alone would probably leave the phone unable to wake up.
- Not measured: `munchfts` checks the touch chip every 8 ms, also in standby. To see what that costs, compare 30 minutes of sleep on battery with the touch device on and off.

## Testing hibernation

- On the screen, a crash looks the same as a normal power-off: black, then off.
- Keep crash dumps on. With dumps off, the event log had no error code.
- Save your work, leave Notepad open with some text, run `shutdown /h`, and wait 3 minutes before turning the phone on.
- If Notepad is still open with the text, hibernation worked. If not, look in the System log:

| Event | Meaning |
| :--- | :--- |
| Kernel-Boot 27 | Boot type `0x0` is a fresh start, `0x2` is a resume |
| Kernel-Boot 16 | Resuming failed, with the error code |
| Kernel-Power 41 | Unclean stop. The details can include the crash code |
| WER-SystemErrorReporting 1001 | Crash code, parameters and dump file |

Dumps contain parts of memory. Do not publish them.
