/** @file
  Switch the Wi-Fi chip off and on again while the PCIe controller stays up.  Shared by the firmware self-test and
  windows/munchload, so that the firmware tries exactly what the Windows driver does.

  Uses the platform functions declared in MunchPowerDump.h.
**/

#ifndef MUNCH_CHIP_CYCLE_H_
#define MUNCH_CHIP_CYCLE_H_

typedef enum {
  ChipCycleRefused,                              // not set up as expected: nothing was changed
  ChipCycleLost,                                 // the chip did not come back: do not access it
  ChipCycleDone                                  // the chip answers, with its configuration space at the defaults
} CHIP_CYCLE_RESULT;

/** The caller must have taken memory access and bus mastering away from the chip. **/
CHIP_CYCLE_RESULT
ChipPowerCycle (
  void
  );

#endif
