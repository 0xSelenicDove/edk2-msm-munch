/** @file
  Firmware download self-test for the QCA6390, independent of Windows.
**/

#ifndef MUNCH_PCIE_SELF_TEST_H_
#define MUNCH_PCIE_SELF_TEST_H_

#include <Uefi.h>

/**
  Ask the chip's boot ROM to fetch its firmware from RAM and log the outcome.  Leaves the endpoint disabled;
  the caller must power-cycle the chip afterwards.

  @param RpCfg  Config space of the root port.
  @param EpCfg  Config space of the chip.
  @param Bar    Free, 1 MB aligned address in the PCIe memory window for the chip's registers.
**/
VOID
WifiLoadSelfTest (
  IN UINT32  RpCfg,
  IN UINT32  EpCfg,
  IN UINT32  Bar
  );

/**
  Repeat the download when the operating system takes over, after the other drivers' ExitBootServices handlers, and
  show the result on the screen for a while.  Call after WifiLoadSelfTest, with the chip powered up again.
**/
VOID
WifiHandoverTestPrepare (
  VOID
  );

/** From now on log lines only go to the screen, without boot services. **/
VOID
LogSwitchToLate (
  VOID
  );

/** Log power, clocks and link state.  FALSE if the chip cannot be reached (safe to call then). **/
BOOLEAN
WifiLinkIsUp (
  VOID
  );

/** Repeat the results in short form, e.g. as the last lines on the screen. **/
VOID
WifiLoadSelfTestSummary (
  VOID
  );

#endif
