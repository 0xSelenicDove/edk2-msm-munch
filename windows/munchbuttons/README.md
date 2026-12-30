# munchbuttons - volume keys on munch

A small Windows driver that turns the two volume keys into a normal volume control. Works on the phone (2026-12-30). It
needs no change of the firmware.

Volume up is GPIO 6 of the PM8150 power chip, volume down its reset key input. The driver only reads them, 50 times per
second, and stops while the screen is off. So the keys do nothing then.

With test signing on, in an administrator PowerShell in the folder with the files of the `munchbuttons-arm64` build:

```powershell
powershell -ExecutionPolicy Bypass -File munchbuttons-setup.ps1 install
```

`remove` instead of `install` takes it off again.

`buttoncore.c` has no hardware access of its own; `test_buttoncore.c` tests it.
