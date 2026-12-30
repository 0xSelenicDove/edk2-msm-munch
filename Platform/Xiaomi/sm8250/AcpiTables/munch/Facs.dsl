/*
 * Firmware ACPI Control Structure (FACS) for munch.
 *
 * Before Windows hibernates it maps the FACS address from the FADT and reads the
 * hardware signature there. Without this table the address is 0, and reading physical
 * address 0 hangs the core: CLOCK_WATCHDOG_TIMEOUT (0x101). AcpiTableDxe copies the
 * table below 4 GB and fills in the FADT.
 *
 * AcpiPlatformDxe writes a checksum over byte 9, which is inside the hardware
 * signature here. The table is constant, so the signature is the same on every boot,
 * as resuming requires.
 */

[0004]          Signature : "FACS"
[0004]             Length : 00000040
[0004] Hardware Signature : 00000000
[0004] 32 Firmware Waking Vector : 00000000
[0004]        Global Lock : 00000000
[0004] Flags (decoded below) : 00000000
       S4BIOS Support Present : 0
   64-bit Wake Supported (V2) : 0
[0008] 64 Firmware Waking Vector : 0000000000000000
[0001]            Version : 02
[0003]           Reserved : 000000
[0004] OspmFlags (decoded below) : 00000000
64-bit Wake Env Required (V2) : 0
