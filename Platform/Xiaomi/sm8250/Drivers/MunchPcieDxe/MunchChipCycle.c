/** @file
  Switch the Wi-Fi chip off and on again.  See MunchChipCycle.h.

  Same steps and waits as the bring-up in MunchPcieDxe.c.  The controller has to be reset as well: without that it keeps
  reporting the old link and never finds the chip again.  Under Windows its settings belong to the operating system, so
  they are read before and written back afterwards.
**/

#include "MunchChipCycle.h"
#include "MunchPowerDump.h"
#include "MunchPciePhySeq.h"

#define COUNT(a)              (sizeof (a) / sizeof ((a)[0]))

#define TLMM_NORTH            0x0F900000U
#define TLMM_PIN_SIZE         0x1000U
#define PIN_WLAN_EN           20U
#define PIN_PERST             79U
#define PIN_OUTPUT            0x200U             // in the control register
#define PIN_FUNCTION          0x3CU              // 0: plain GPIO
#define PIN_HIGH              0x2U               // in the value register

#define GCC_CONTROLLER_RESET  0x0016B000U
#define GCC_PHY_RESET         0x0016C01CU
#define RESET_ASSERTED        0x1U
#define RESET_US              1000U
#define AFTER_RESET_US        2500U

#define PARF                  0x01C00000U
#define PARF_SYS_CTRL         PARF
#define BLOCK_CHIP_BUS        0x40000000U
#define SID_TABLE             (PARF + 0x2000U)       // which device a memory access comes from, see MunchPcieSmmu.c
#define SID_ENTRIES           256U
#define SID_CONFIG            (PARF + 0x2C00U)
#define BLOCK_ROOT_BUS        0x04000000U        // hides everything behind the port's 4 KB, also the iATU
#define PARF_LTSSM            0x01C001B0U
#define LTSSM_ENABLE          0x100U

#define PHY                   0x01C06000U
#define PHY_STATUS            (PHY + 0x814U)
#define PHY_NOT_READY         0x40U
#define PHY_POLLS             100U
#define AFTER_PHY_US          1000U

#define ROOT_PORT             0x60000000U
#define PORT_CLASS            (ROOT_PORT + 0x008U)
#define PORT_BAR0             (ROOT_PORT + 0x010U)
#define PORT_BAR1             (ROOT_PORT + 0x014U)
#define PORT_LANES            (ROOT_PORT + 0x710U)
#define PORT_LANES_MASK       0x003F0000U
#define PORT_GEN2             (ROOT_PORT + 0x80CU)
#define PORT_GEN2_MASK        0x00001F00U
#define PORT_UNLOCK           (ROOT_PORT + 0x8BCU)   // bit 0: read-only fields can be written
#define PORT_SHADOW           (ROOT_PORT + 0xFC4U)   // bit 0: writes go to the size masks of the BARs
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
  int           Needed;                          // to reach the chip
} PORT_REGISTER;

// Identity and lanes, see UnlockedSetup.  The controller comes out of its reset without them.
static const PORT_REGISTER  mFixed[] = {
  { 0x000, 0xFFFFFFFF, 1 }, { 0x008, 0xFFFFFFFF, 1 }, { 0x010, 0xFFFFFFFF, 1 }, { 0x014, 0xFFFFFFFF, 1 },
  { 0x710, PORT_LANES_MASK, 1 }, { 0x80C, PORT_GEN2_MASK, 1 }
};

// Wrapper around the controller, in the order of ParfInit and EcamSetup.  PARF_SYS_CTRL is handled separately.
static const unsigned int  mParf[] = {
  0x1000, 0x040, 0x168, 0x174, 0x1A8, 0x16C, 0x358,
  0x380, 0x384, 0x360, 0x364, 0x368, 0x36C, 0x370, 0x374, 0x378, 0x37C,
  0x398, 0x39C, 0x3A0, 0x3A4, 0x3A8, 0x3AC, 0x3B0, 0x3B4
};

static const PORT_REGISTER  mWritable[] = {
  { 0x018, 0x00FFFFFF, 1 }, { 0x01C, 0x0000FFFF, 0 }, { 0x020, 0xFFFFFFFF, 1 }, { 0x024, 0xFFFFFFFF, 0 },
  { 0x028, 0xFFFFFFFF, 0 },
  { 0x02C, 0xFFFFFFFF, 0 }, { 0x03C, 0xFFFFFFFF, 0 }, { 0x044, 0x00007FFF, 0 }, { 0x054, 0xFFFFFFFF, 0 }, { 0x058, 0xFFFFFFFF, 0 },
  { 0x05C, 0xFFFFFFFF, 0 }, { 0x050, 0xFFFFFFFF, 0 }, { 0x078, 0x0000FFFF, 0 }, { 0x080, 0x0000FFFF, 0 }, { 0x08C, 0x0000FFFF, 0 },
  { 0x098, 0x0000FFFF, 0 }, { 0x0A0, 0x0000FFFF, 0 }, { 0x108, 0xFFFFFFFF, 0 }, { 0x10C, 0xFFFFFFFF, 0 }, { 0x114, 0xFFFFFFFF, 0 },
  { 0x004, 0x0000FFFF, 1 }
};

// The enable bit is in the second register: written last.
static const unsigned int  mIatu[] = { 0x08, 0x0C, 0x10, 0x20, 0x14, 0x18, 0x00, 0x04 };

static unsigned int  mSavedControl;              // PARF_SYS_CTRL
static unsigned int  mSavedParf[COUNT (mParf)];
static unsigned int  mSavedSid[SID_ENTRIES];
static unsigned int  mSavedSidConfig;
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

  mSavedControl = Control;
  for (I = 0; I < COUNT (mParf); I++) {
    mSavedParf[I] = PowerRead (PARF + mParf[I]);
  }
  for (I = 0; I < SID_ENTRIES; I++) {
    mSavedSid[I] = PowerRead (SID_TABLE + I * 4);
  }
  mSavedSidConfig = PowerRead (SID_CONFIG);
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

static void
SetReset (
  unsigned int  Address,
  unsigned int  Asserted
  )
{
  PowerWrite (Address, (PowerRead (Address) & ~RESET_ASSERTED) | Asserted);
  (void)PowerRead (Address);
}

/** Without this table the chip's memory accesses get no answer. **/
static int
RestoreSidTable (
  void
  )
{
  unsigned int  Now;
  unsigned int  I;

  PowerWrite (SID_CONFIG, mSavedSidConfig);
  for (I = 0; I < SID_ENTRIES; I++) {
    Now = PowerRead (SID_TABLE + I * 4);
    if ((Now != mSavedSid[I]) && (mSavedSid[I] != 0)) {
      LogChange ("table was lost", I, mSavedSid[I], Now);
    }
    PowerWrite (SID_TABLE + I * 4, mSavedSid[I]);
  }
  for (I = 0; I < SID_ENTRIES; I++) {
    Now = PowerRead (SID_TABLE + I * 4);
    if (Now != mSavedSid[I]) {
      LogChange ("table did not take", I, mSavedSid[I], Now);
      return 0;
    }
  }
  return 1;
}

/** Nothing may read the controller while it is held in reset. **/
static void
ResetController (
  void
  )
{
  SetReset (GCC_CONTROLLER_RESET, RESET_ASSERTED);
  SetReset (GCC_PHY_RESET, RESET_ASSERTED);
  PowerDelayUs (RESET_US);
  SetReset (GCC_PHY_RESET, 0);
  SetReset (GCC_CONTROLLER_RESET, 0);
  PowerDelayUs (AFTER_RESET_US);
}

static void
RestoreParf (
  void
  )
{
  unsigned int  I;

  PowerWrite (PARF + mParf[0], mSavedParf[0]);
  PowerWrite (PARF_SYS_CTRL, mSavedControl & ~(BLOCK_ROOT_BUS | BLOCK_CHIP_BUS));
  for (I = 1; I < COUNT (mParf); I++) {
    PowerWrite (PARF + mParf[I], mSavedParf[I]);
  }
  (void)PowerRead (PARF_SYS_CTRL);
}

static int
StartPhy (
  void
  )
{
  unsigned int  I;

  for (I = 0; I < COUNT (mPhySeq); I++) {
    PowerWrite (PHY + mPhySeq[I].Offset, mPhySeq[I].Value);
    if (mPhySeq[I].DelayUs != 0) {
      PowerDelayUs (mPhySeq[I].DelayUs);
    }
  }
  for (I = 0; I < PHY_POLLS; I++) {
    if ((PowerRead (PHY_STATUS) & PHY_NOT_READY) == 0) {
      return 1;
    }
    PowerDelayUs (POLL_US);
  }
  LogValue ("phy not ready", 0, PowerRead (PHY_STATUS));
  return 0;
}

static void
SetField (
  unsigned int  Address,
  unsigned int  Mask,
  unsigned int  Value
  )
{
  PowerWrite (Address, (PowerRead (Address) & ~Mask) | (Value & Mask));
}

/** What RootPortInit sets through the side door for read-only fields. **/
static void
UnlockedSetup (
  void
  )
{
  SetField (PORT_UNLOCK, 1, 1);
  SetField (PORT_LANES, PORT_LANES_MASK, mSavedFixed[4]);
  SetField (PORT_GEN2, PORT_GEN2_MASK, mSavedFixed[5]);
  PowerWrite (PORT_CLASS, mSavedFixed[1]);
  PowerWrite (PORT_SHADOW, 1);
  PowerWrite (PORT_BAR0, 0);
  PowerWrite (PORT_BAR1, 0);
  PowerWrite (PORT_SHADOW, 0);
  PowerWrite (PORT_BAR0, 0);
  PowerWrite (PORT_BAR1, 0);
  SetField (PORT_UNLOCK, 1, 0);
}

/** Returns 0 if the port did not take a setting that is needed to reach the chip. **/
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

  UnlockedSetup ();
  for (I = 0; I < COUNT (mFixed); I++) {
    Now = PowerRead (ROOT_PORT + mFixed[I].Offset);
    if (((Now ^ mSavedFixed[I]) & mFixed[I].Mask) != 0) {
      LogChange ("port is different", mFixed[I].Offset, mSavedFixed[I], Now);
      Good = 0;
    }
  }
  for (I = 0; (I < COUNT (mWritable)) && Good; I++) {
    Address = ROOT_PORT + mWritable[I].Offset;
    Saved   = mSavedWritable[I] & mWritable[I].Mask;
    PowerWrite (Address, Saved);
    Now = PowerRead (Address);
    if ((Now & mWritable[I].Mask) != Saved) {
      LogChange ("port did not take", mWritable[I].Offset, mSavedWritable[I], Now);
      Good = !mWritable[I].Needed;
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
  unsigned int  Address;
  unsigned int  I;
  unsigned int  J;
  int           Good = 1;

  for (I = 0; I < IATU_REGIONS; I++) {
    for (J = 0; J < COUNT (mIatu); J++) {
      Address = IATU + I * IATU_REGION_SIZE + mIatu[J];
      PowerWrite (Address, mSavedIatu[I][J]);
      if (PowerRead (Address) != mSavedIatu[I][J]) {
        LogChange ("window did not take", Address - IATU, mSavedIatu[I][J], PowerRead (Address));
        Good = 0;
      }
    }
  }
  PowerWrite (PARF_SYS_CTRL, mSavedControl);     // hides the windows' registers again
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
  ResetController ();
  RestoreParf ();
  if (!RestoreSidTable () || !StartPhy ()) {
    return ChipCycleLost;
  }
  PowerDelayUs (AFTER_PHY_US + POWER_TO_RESET_US);
  PowerWrite (PinValue (PIN_PERST), PIN_HIGH);
  PowerDelayUs (RESET_TO_LINK_US);

  if (!RestorePort ()) {
    return ChipCycleLost;
  }
  if ((PowerRead (PORT_LINK_STATUS) & LINK_ACTIVE) != 0) {
    LogValue ("old link status", 0, PowerRead (PORT_LINK_STATUS));
    return ChipCycleLost;
  }
  PowerWrite (PARF_LTSSM, PowerRead (PARF_LTSSM) | LTSSM_ENABLE);
  if (!WaitForLink () || !RestoreIatu ()) {
    return ChipCycleLost;
  }
  PowerDelayUs (LINK_TO_CONFIG_US);
  return WaitForChip () ? ChipCycleDone : ChipCycleLost;
}
