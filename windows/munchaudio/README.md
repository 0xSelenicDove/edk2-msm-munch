# munchaudio - built-in sound on munch (work in progress)

This folder holds two drivers for the built-in speakers and the microphone. Use one at a time:

- `munchaudio`: the Windows sound device, with volume and mute. Works on the phone (2026-12-30).
  Sound after hibernation is not tested yet.
- `munchadsp`: a test that runs once and plays a two-second quiet tune. All seven notes were heard on 2026-12-30.

Both start the audio processor (ADSP) with the phone's own firmware and set up the two speaker amps (TFA9874, I2C 0x34
and 0x35). `ampsetup.c` refuses to switch an amp on with the booster on or a high gain, because there is no speaker
protection yet. Nothing is flashed. The top microphone is not used yet.

While sound plays, the ADSP can reach all memory below 4 GB (`smmucore.c`). That entry of the memory protection unit is
put back afterwards. Letting it reach the sound buffer only is still to do.

## Install the sound device

You need `adsp.mdt` and `adsp.b00`, `adsp.b01`, ... from your own phone (`/vendor/firmware_mnt/image`, needs root) in a
folder `adsp` next to the driver files, and test signing. In an administrator PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File munchaudio-setup.ps1 install
```

The same command updates a driver that is already there; it does not need the folder `adsp` then. `remove` takes it off
again. The log is `C:\Windows\Temp\munch-audio-driver.log`.

If Windows crashes while the driver starts the hardware, the driver stays off after the restart and Device Manager shows
code 10. `retry` instead of `install` lets it try again.

- One stream each way, 48 kHz, 16 bit, stereo. Windows converts everything else.
- The microphone is the bottom one, the same sound on both channels. It is on only while a program records, and its first
  300 ms are silent. A test recording was heard on 2026-12-31; as a Windows microphone it is not tried yet.
- The speakers and the memory access go off 3 seconds after the last sound. The ADSP keeps running until Windows
  hibernates, shuts down or stops the driver, and starts again with the next sound.
- The sound is 80 ms behind.

## Run the test

The ADSP firmware belongs to Qualcomm and Xiaomi and is not in this repository. Copy `adsp.mdt` and `adsp.b00`,
`adsp.b01`, ... from your own phone (`/vendor/firmware_mnt/image`, needs root) into a folder `adsp` next to
`munchadsp.sys` and `munch-adsp-test.cmd`, then start the script from an administrator window. Test signing has to be on.
The log is copied next to the script as `munch-audio.log`.

## Files

| File | Purpose |
|---|---|
| `adapter.cpp`, `wave.cpp`, `topology.cpp` | the sound device as Windows sees it |
| `sound.c` | start, stop and power of the whole device |
| `playback.c`, `recording.c` | the two threads that feed the ADSP and Windows and switch the hardware on and off |
| `ring.c`, `worker.c` | buffer shared with Windows; thread that can be put aside |
| `hardware.c` | the ADSP, shared by both threads |
| `guard.c` | keeps a crashing driver from starting again |
| `munchadsp.c` | the test |
| `speakers.c` | amps and the link to them |
| `stream.c` | sound from Windows memory to the ADSP |
| `ampbus.c` | I2C to the amps over two pins |
| `adsp.c` | start and stop, packets to the audio services |
| `firmwarecalls.c`, `smc.asm` | secure firmware, power controller, supply votes |
| `soundmemory.c` | memory that the ADSP may reach while sound runs |
| `microphone.c`, `micchip` | the bottom microphone: chip (WCD938x), SoundWire bus, TX macro |
| `capture.c` | sound from the ADSP to Windows memory |
| `smemcore`, `smp2pcore`, `glinkcore`, `mdtcore`, `ampcore`, `ampsetup`, `afecore`, `swrcore`, `streamcore`, `tunecore`, `smmucore`, `playcore` | logic without hardware access; `run-tests.sh` tests it |

## Credits

The start sequence follows Linux and two open-source Windows drivers for the same chip: lgs3137's `elish-audio`
(`windows_oem_xiaomi_elish`) and nishant713's `woa-pipa-v2`, both BSD-2-Clause-Patent.
