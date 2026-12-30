# munchaudio - built-in sound on munch (work in progress)

There is no sound yet. So far this folder holds `munchadsp`, a silent test driver that runs once:

1. reads the ID of the two speaker amps (TFA9874, I2C 0x34 and 0x35),
2. starts the audio processor (ADSP) with the phone's own firmware,
3. asks its audio service for its state and version,
4. shuts the audio processor down again.

It plays nothing, changes no amp register and flashes nothing. It works on the phone (2026-12-30): both amps answer,
the ADSP is ready 23 ms after its start, its audio service answers, and it shuts down cleanly.

## Run it

The ADSP firmware belongs to Qualcomm and Xiaomi and is not in this repository. Copy `adsp.mdt` and `adsp.b00`,
`adsp.b01`, ... from your own phone (`/vendor/firmware_mnt/image`, needs root) into a folder `adsp` next to
`munchadsp.sys` and `munch-adsp-test.cmd`, then start the script from an administrator window. Test signing has to be on.
The log is copied next to the script as `munch-audio.log`.

## Files

| File | Purpose |
|---|---|
| `munchadsp.c` | the test itself and the amp pins |
| `adsp.c` | start and stop, packets to the audio services |
| `firmwarecalls.c`, `smc.asm` | secure firmware, power controller, supply votes |
| `smemcore`, `smp2pcore`, `glinkcore`, `mdtcore`, `ampcore` | logic without hardware access; `run-tests.sh` tests it |

## Credits

The start sequence follows Linux and two open-source Windows drivers for the same chip: lgs3137's `elish-audio`
(`windows_oem_xiaomi_elish`) and nishant713's `woa-pipa-v2`, both BSD-2-Clause-Patent.
