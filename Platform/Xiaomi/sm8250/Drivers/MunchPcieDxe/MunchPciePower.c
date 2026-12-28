/** @file
  Connects MunchPowerDump.c to the firmware's register access and log.
**/

#include <Uefi.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>

#include "MunchPcieSmmu.h"
#include "MunchPowerDump.h"

unsigned int
PowerRead (
  unsigned int  Address
  )
{
  return MmioRead32 (Address);
}

void
PowerWrite (
  unsigned int  Address,
  unsigned int  Value
  )
{
  MmioWrite32 (Address, Value);
}

void
PowerDelayUs (
  unsigned int  Us
  )
{
  MicroSecondDelay (Us);
}

void
PowerLog (
  const char          *Name,
  unsigned int        Number,
  const unsigned int  *Values,
  unsigned int        Count
  )
{
  unsigned int  I;

  LogQuiet (L"power %a %x:", Name, Number);
  for (I = 0; I < Count; I++) {
    LogQuiet (L" %02x", Values[I]);
  }
  LogQuiet (L"\r\n");
}
