/** @file
  Snapshot of the supplies, clocks and pins around the Wi-Fi chip, in the same format from the firmware and from
  Windows (windows/munchload), so that the two logs can be compared.

  No EDK2 and no Windows calls in here: the platform provides the functions below.
**/

#ifndef MUNCH_POWER_DUMP_H_
#define MUNCH_POWER_DUMP_H_

// ---- provided by the platform.  Addresses are physical.
unsigned int
PowerRead (
  unsigned int  Address
  );

void
PowerWrite (
  unsigned int  Address,
  unsigned int  Value
  );

void
PowerDelayUs (
  unsigned int  Us
  );

/** One line of the log: a name, a number (offset, rail, ...) and some values. **/
void
PowerLog (
  const char          *Name,
  unsigned int        Number,
  const unsigned int  *Values,
  unsigned int        Count
  );

// ---- the snapshot

/** Log everything.  Changes nothing: the only writes are the read commands to the PMIC arbiter. **/
void
PowerDump (
  void
  );

/** Number of supplies of the Wi-Fi chip that are off or below what the firmware asked for. **/
unsigned int
PowerCountLowRails (
  void
  );

/**
  Ask the power controller again for what the firmware asked for at start, only for the supplies that are low.
  Returns the number of supplies it answered for.
**/
unsigned int
PowerRestoreLowRails (
  void
  );

#endif
