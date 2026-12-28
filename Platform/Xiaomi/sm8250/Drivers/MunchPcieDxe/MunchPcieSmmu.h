/** @file
  Shared declarations of MunchPcieDxe: logging, and the memory-access (SMMU) setup of PCIe RC0.
**/

#ifndef MUNCH_PCIE_SMMU_H_
#define MUNCH_PCIE_SMMU_H_

#include <Uefi.h>

/** Log line: on screen and in the buffer. **/
VOID
Log (
  IN CONST CHAR16  *Format,
  ...
  );

/** Log line: buffer (file) only, for bulk data. **/
VOID
LogQuiet (
  IN CONST CHAR16  *Format,
  ...
  );

/** Write the whole log to the ESP.  Best effort. **/
VOID
LogFlush (
  VOID
  );

/**
  Let the devices behind PCIe RC0 read and write memory: program the controller's BDF -> stream ID
  table, then give the two RC0 streams an SMMU bypass entry.  Entries of other devices are only read.
**/
VOID
SmmuAllowPcie0 (
  VOID
  );

/** TRUE if the chip's stream still has the pass-through entry made by SmmuAllowPcie0.  Logs what it finds. **/
BOOLEAN
SmmuWifiPasses (
  VOID
  );

/** Let the chip use addresses above 4 GB.  SmmuAllowPcie0 switches this on; off is only for the self-test. **/
VOID
SmmuWideAddresses (
  IN BOOLEAN  On
  );

/** Self-test: forget / log the SMMU faults recorded so far. **/
VOID
SmmuFaultsClear (
  VOID
  );

VOID
SmmuFaultsLog (
  VOID
  );

#endif
