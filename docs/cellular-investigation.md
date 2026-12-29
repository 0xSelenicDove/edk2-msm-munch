# Cellular investigation (munch)

**English** | [简体中文](cellular-investigation.zh-CN.md)

Windows on munch has no cellular service. For network access, use USB tethering or a USB Ethernet adapter.

## Findings

The phone connects to an external Qualcomm Snapdragon X55 (SDX55) modem over PCIe/MHI. The Windows cellular stack examined during the port expects an integrated modem. It did not provide a confirmed driver path for the X55.

There are no Windows test results for modem enumeration, SIM detection or mobile data on this phone.
