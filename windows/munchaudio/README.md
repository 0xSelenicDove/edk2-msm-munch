# munchaudio - built-in sound on munch (work in progress)

There is no sound device in Windows yet. So far this folder holds `munchadsp`, a test driver that runs once:

1. starts the audio processor (ADSP) with the phone's own firmware and waits for its audio service,
2. sets up the two speaker amps (TFA9874, I2C 0x34 and 0x35): booster off, gain at a quarter of the default,
3. lets the ADSP make two short beeps on the top and two on the bottom speaker,
4. switches the amps and the audio processor off again.

On the phone (2026-12-30) the top speaker plays both beeps. The bottom amp stopped with a stream error, because both of
its inputs listened to the same slot; the fix has not run on a phone yet. `ampsetup.c` refuses to switch an amp on with the booster on or a high gain, because there is no speaker protection
yet. Nothing is flashed.

## Run it

The ADSP firmware belongs to Qualcomm and Xiaomi and is not in this repository. Copy `adsp.mdt` and `adsp.b00`,
`adsp.b01`, ... from your own phone (`/vendor/firmware_mnt/image`, needs root) into a folder `adsp` next to
`munchadsp.sys` and `munch-adsp-test.cmd`, then start the script from an administrator window. Test signing has to be on.
The log is copied next to the script as `munch-audio.log`.

## Files

| File | Purpose |
|---|---|
| `munchadsp.c` | the test itself |
| `ampbus.c` | I2C to the amps over two pins |
| `adsp.c` | start and stop, packets to the audio services |
| `firmwarecalls.c`, `smc.asm` | secure firmware, power controller, supply votes |
| `smemcore`, `smp2pcore`, `glinkcore`, `mdtcore`, `ampcore`, `ampsetup`, `afecore` | logic without hardware access; `run-tests.sh` tests it |

## Credits

The start sequence follows Linux and two open-source Windows drivers for the same chip: lgs3137's `elish-audio`
(`windows_oem_xiaomi_elish`) and nishant713's `woa-pipa-v2`, both BSD-2-Clause-Patent.
