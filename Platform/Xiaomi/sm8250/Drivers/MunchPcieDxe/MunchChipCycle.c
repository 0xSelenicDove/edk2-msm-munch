/** @file
  Switch the Wi-Fi chip off and on again.  See MunchChipCycle.h.

  Same pins and waits as the bring-up in MunchPcieDxe.c, but without resetting the controller: under Windows its
  settings belong to the operating system.  If the lost link makes the controller forget them they are written back.
**/

#include "MunchChipCycle.h"
#include "MunchPowerDump.h"

#define COUNT(a)              (sizeof (a) / sizeof ((a)[0]))

#define TLMM_NORTH            0x0F900000U
#define TLMM_PIN_SIZE         0x1000U
#define PIN_WLAN_EN           20U
#define PIN_PERST             79U
#define PIN_OUTPUT            0x200U             // in the control register
#define PIN_FUNCTION          0x3CU              // 0: plain GPIO
#define PIN_HIGH              0x2U               // in the value register

#define PARF_SYS_CTRL         0x01C00000U
#define BLOCK_ROOT_BUS        0x04000000U        // hides everything behind the port's 4 KB, also the iATU
#define PARF_LTSSM            0x01C001B0U
#define LTSSM_ENABLE          0x100U

#define ROOT_PORT             0x60000000U
#define PORT_LINK_STATUS      (ROOT_PORT + 0x80U)
#define LINK_ACTIVE           0x20000000U
#define IATU                  0x60001000U
#define IATU_REGION_SIZE      0x200U
#define IATU_REGIONS          2U                 // configuration space of the chip, memory
#define IATU_ENABLED          0x80000000U
#define CHIP_CONFIG           0x60100000U
#define CHIP_ID               0x110117CBU
#define NO_ANSWER             0xFFFFFFFFU

#define OFF_US                100000U
#define POWER_TO_RESET_US     100000U
#define RESET_TO_LINK_US      100000U
#define LINK_TO_CONFIG_US     100000U
#define POLL_US               1000U
#define LINK_POLLS            1000U
#define ID_POLLS              100U

typedef struct {
  unsigned int  Offset;
  unsigned int  Mask;                            // without status bits, which are cleared by writing 1
} PORT_REGISTER;

// Set by the firmware through a side door: if these change the controller was reset and cannot be repaired here.
static const PORT_REGISTER  mFixed[] = {
  { 0x000, 0xFFFFFFFF }, { 0x008, 0xFFFFFFFF }, { 0x710, 0x003F0000 }, { 0x80C, 0x00001F00 }
};

static const PORT_REGISTER  mWritable[] = {
  { 0x018, 0x00FFFFFF }, { 0x01C, 0x0000FFFF }, { 0x020, 0xFFFFFFFF }, { 0x024, 0xFFFFFFFF }, { 0x028, 0xFFFFFFFF },
  { 0x02C, 0xFFFFFFFF }, { 0x03C, 0xFFFFFFFF }, { 0x044, 0x00007FFF }, { 0x054, 0xFFFFFFFF }, { 0x058, 0xFFFFFFFF },
  { 0x05C, 0xFFFFFFFF }, { 0x050, 0xFFFFFFFF }, { 0x078, 0x0000FFFF }, { 0x080, 0x0000FFFF }, { 0x08C, 0x0000FFFF },
  { 0x098, 0x0000FFFF }, { 0x0A0, 0x0000FFFF }, { 0x108, 0xFFFFFFFF }, { 0x10C, 0xFFFFFFFF }, { 0x114, 0xFFFFFFFF },
  { 0x004, 0x0000FFFF }
};

// The enable bit is in the second register: written last.
static const unsigned int  mIatu[] = { 0x08, 0x0C, 0x10, 0x20, 0x14, 0x18, 0x00, 0x04 };

static unsigned int  mSavedFixed[COUNT (mFixed)];
static unsigned int  mSavedWritable[COUNT (mWritable)];
static unsigned int  mSavedIatu[IATU_REGIONS][COUNT (mIatu)];

static unsigned int
PinValue (
  unsigned int  Pin
  )
{
  return TLMM_NORTH + Pin * TLMM_PIN_SIZE + 4;
}

static int
PinIsHighOutput (
  unsigned int  Pin
  )
{
  unsigned int  Control = PowerRead (TLMM_NORTH + Pin * TLMM_PIN_SIZE);

  return ((Control & (PIN_OUTPUT | PIN_FUNCTION)) == PIN_OUTPUT) && ((PowerRead (PinValue (Pin)) & PIN_HIGH) != 0);
}

static void
LogValue (
  const char    *Name,
  unsigned int  Number,
  unsigned int  Value
  )
{
  PowerLog (Name, Number, &Value, 1);
}

static void
LogChange (
  const char    *Name,
  unsigned int  Number,
  unsigned int  Before,
  unsigned int  After
  )
{
  unsigned int  Values[2];

  Values[0] = Before;
  Values[1] = After;
  PowerLog (Name, Number, Values, 2);
}

static void
SaveSettings (
  void
  )
{
  unsigned int  Control = PowerRead (PARF_SYS_CTRL);
  unsigned int  I;
  unsigned int  J;

  for (I = 0; I < COUNT (mFixed); I++) {
    mSavedFixed[I] = PowerRead (ROOT_PORT + mFixed[I].Offset);
  }
  for (I = 0; I < COUNT (mWritable); I++) {
    mSavedWritable[I] = PowerRead (ROOT_PORT + mWritable[I].Offset);
  }
  PowerWrite (PARF_SYS_CTRL, Control & ~BLOCK_ROOT_BUS);
  (void)PowerRead (PARF_SYS_CTRL);
  for (I = 0; I < IATU_REGIONS; I++) {
    for (J = 0; J < COUNT (mIatu); J++) {
      mSavedIatu[I][J] = PowerRead (IATU + I * IATU_REGION_SIZE + mIatu[J]);
    }
  }
  PowerWrite (PARF_SYS_CTRL, Control);
  (void)PowerRead (PARF_SYS_CTRL);
}

static int
IsAsExpected (
  void
  )
{
  unsigned int  I;

  if (!PinIsHighOutput (PIN_WLAN_EN) || !PinIsHighOutput (PIN_PERST)) {
    return 0;
  }
  if (((PowerRead (PARF_LTSSM) & LTSSM_ENABLE) == 0) || ((PowerRead (PORT_LINK_STATUS) & LINK_ACTIVE) == 0)) {
    return 0;
  }
  SaveSettings ();
  for (I = 0; I < IATU_REGIONS; I++) {
    if ((mSavedIatu[I][COUNT (mIatu) - 1] == NO_ANSWER) ||
        ((mSavedIatu[I][COUNT (mIatu) - 1] & IATU_ENABLED) == 0)) {
      return 0;
    }
  }
  return 1;
}

/** Returns 0 if the port cannot be brought back to its settings. **/
static int
RestorePort (
  void
  )
{
  unsigned int  Address;
  unsigned int  Saved;
  unsigned int  Now;
  unsigned int  I;
  int           Good = 1;

  for (I = 0; I < COUNT (mFixed); I++) {
    Now = PowerRead (ROOT_PORT + mFixed[I].Offset);
    if (((Now ^ mSavedFixed[I]) & mFixed[I].Mask) != 0) {
      LogChange ("port was reset", mFixed[I].Offset, mSavedFixed[I], Now);
      Good = 0;
    }
  }
  if (!Good) {
    return 0;
  }
  for (I = 0; I < COUNT (mWritable); I++) {
    Address = ROOT_PORT + mWritable[I].Offset;
    Saved   = mSavedWritable[I] & mWritable[I].Mask;
    Now     = PowerRead (Address);
    if ((Now & mWritable[I].Mask) == Saved) {
      continue;
    }
    LogChange ("port changed", mWritable[I].Offset, mSavedWritable[I], Now);
    PowerWrite (Address, Saved);
    if ((PowerRead (Address) & mWritable[I].Mask) != Saved) {
      LogValue ("port stays", mWritable[I].Offset, PowerRead (Address));
      Good = 0;
    }
  }
  return Good;
}

/** The address windows to the chip.  Without them an access to the chip would go to a wrong place. **/
static int
RestoreIatu (
  void
  )
{
  unsigned int  Control = PowerRead (PARF_SYS_CTRL);
  unsigned int  Address;
  unsigned int  Now;
  unsigned int  I;
  unsigned int  J;
  int           Good = 1;

  PowerWrite (PARF_SYS_CTRL, Control & ~BLOCK_ROOT_BUS);
  (void)PowerRead (PARF_SYS_CTRL);
  for (I = 0; I < IATU_REGIONS; I++) {
    for (J = 0; J < COUNT (mIatu); J++) {
      Address = IATU + I * IATU_REGION_SIZE + mIatu[J];
      Now     = PowerRead (Address);
      if (Now == mSavedIatu[I][J]) {
        continue;
      }
      LogChange ("window changed", I * IATU_REGION_SIZE + mIatu[J], mSavedIatu[I][J], Now);
      PowerWrite (Address, mSavedIatu[I][J]);
      if (PowerRead (Address) != mSavedIatu[I][J]) {
        Good = 0;
      }
    }
  }
  PowerWrite (PARF_SYS_CTRL, Control);
  (void)PowerRead (PARF_SYS_CTRL);
  return Good;
}

static int
WaitForLink (
  void
  )
{
  unsigned int  I;

  for (I = 0; I < LINK_POLLS; I++) {
    if ((PowerRead (PORT_LINK_STATUS) & LINK_ACTIVE) != 0) {
      LogValue ("link up after ms", I, PowerRead (PORT_LINK_STATUS));
      return 1;
    }
    PowerDelayUs (POLL_US);
  }
  LogValue ("link stays down", 0, PowerRead (PORT_LINK_STATUS));
  return 0;
}

static int
WaitForChip (
  void
  )
{
  unsigned int  Id = NO_ANSWER;
  unsigned int  I;

  for (I = 0; I < ID_POLLS; I++) {
    Id = PowerRead (CHIP_CONFIG);
    if (Id == CHIP_ID) {
      return 1;
    }
    PowerDelayUs (POLL_US);
  }
  LogValue ("no chip", 0, Id);
  return 0;
}

CHIP_CYCLE_RESULT
ChipPowerCycle (
  void
  )
{
  if (!IsAsExpected ()) {
    LogValue ("cycle refused", 0, PowerRead (PORT_LINK_STATUS));
    return ChipCycleRefused;
  }
  PowerWrite (PinValue (PIN_PERST), 0);
  PowerWrite (PARF_LTSSM, PowerRead (PARF_LTSSM) & ~LTSSM_ENABLE);
  PowerWrite (PinValue (PIN_WLAN_EN), 0);
  PowerDelayUs (OFF_US);
  LogValue ("chip is off", 0, PowerRead (PORT_LINK_STATUS));

  PowerWrite (PinValue (PIN_WLAN_EN), PIN_HIGH);
  PowerDelayUs (POWER_TO_RESET_US);
  PowerWrite (PinValue (PIN_PERST), PIN_HIGH);
  PowerDelayUs (RESET_TO_LINK_US);
  PowerWrite (PARF_LTSSM, PowerRead (PARF_LTSSM) | LTSSM_ENABLE);

  if (!WaitForLink ()) {
    return ChipCycleLost;
  }
  if (!RestorePort () || !RestoreIatu ()) {
    return ChipCycleLost;
  }
  PowerDelayUs (LINK_TO_CONFIG_US);
  return WaitForChip () ? ChipCycleDone : ChipCycleLost;
}
