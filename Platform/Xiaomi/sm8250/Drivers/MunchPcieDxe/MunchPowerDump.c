/** @file
  Snapshot of the supplies, clocks and pins around the Wi-Fi chip.  See MunchPowerDump.h.

  The PMIC is read through the arbiter's observer channels, as MunchTouchDxe does.  The supplies belong to the power
  controller (AOP): they can only be changed by a request to it (RPMh), as in MunchPcieDxe.
**/

#include "MunchPowerDump.h"

#define COUNT(a)              (sizeof (a) / sizeof ((a)[0]))

// ---------------------------------------------------------------- PMIC arbiter (SPMI)
#define ARB_CORE              0x0C440000U
#define ARB_FEATURES          0x004U
#define ARB_APID_MAP          0x900U
#define ARB_MAX_APIDS         512U
#define ARB_OBSERVER          0x0E600000U
#define ARB_CHANNEL_SIZE      0x80U
#define ARB_CMD               0x00U
#define ARB_STATUS            0x08U
#define ARB_READ_DATA         0x18U
#define ARB_EXT_READL         (1U << 27)
#define ARB_DONE              0x1U
#define ARB_ERRORS            0xEU
#define ARB_TIMEOUT_US        1000U
#define NO_APID               0xFFFFFFFFU
#define NO_VALUE              0xFFFFU            // could not be read

#define SID_PM8150            1U                 // supplies; SID 0 has the clock buffers
#define SID_PM8150L           5U
#define SID_PM8150_CLOCKS     0U
#define SMPS_BASE             0x1400U
#define SMPS_SIZE             0x300U
#define LDO_BASE              0x4000U
#define LDO_SIZE              0x100U
#define CLOCK_BASE            0x5000U
#define RAIL_TYPE             0x04U
#define RAIL_VSET_LOW         0x40U
#define RAIL_VSET_HIGH        0x41U
#define RAIL_ENABLE           0x46U
#define RAIL_ENABLED          0x80U

// ---------------------------------------------------------------- power controller requests (RPMh)
#define RSC_BASE              0x18220000U
#define TCS_BASE              (RSC_BASE + 0xD00U)
#define TCS_SIZE              672U
#define TCS_COUNT             9U                 // 2 active, 3 sleep, 3 wake, 1 control
#define TCS_ACTIVE_COUNT      2U
#define TCS_COMMANDS          16U
#define TCS_IRQ_STATUS        0x04U              // of all TCS, from TCS_BASE
#define TCS_IRQ_CLEAR         0x08U
#define TCS_AMC_ENABLE        0x00010000U
#define TCS_AMC_TRIGGER       0x01000000U
#define CMD_WRITE             0x00010108U        // write, response requested, 8 bytes
#define CMD_COMPLETE          0x00010000U
#define VOTE_TIMEOUT_US       100000U
#define RAIL_SETTLE_US        5000U

#define GCC_BASE              0x00100000U
#define TLMM_NORTH            0x0F900000U
#define TLMM_PIN_SIZE         0x1000U

typedef struct {
  const char    *Name;
  unsigned int  Sid;
  unsigned int  Base;
  unsigned int  Size;
  unsigned int  Count;
} RAIL_GROUP;

typedef struct {
  unsigned int  Sid;
  unsigned int  Base;
  unsigned int  Millivolt;                       // what MunchPcieDxe asks for
  unsigned int  Resource;                        // command DB address: voltage at +0, enable at +4
} CHIP_RAIL;

typedef struct {
  unsigned int  Stride;
  unsigned int  Control;
  unsigned int  Enable;
  unsigned int  MsgId;
  unsigned int  Address;
  unsigned int  Data;
  unsigned int  Status;
} TCS_LAYOUT;

static const RAIL_GROUP  mGroups[] = {
  { "pm8150 s", SID_PM8150, SMPS_BASE, SMPS_SIZE, 10 }, { "pm8150 l", SID_PM8150, LDO_BASE, LDO_SIZE, 18 },
  { "pm8150l s", SID_PM8150L, SMPS_BASE, SMPS_SIZE, 8 }, { "pm8150l l", SID_PM8150L, LDO_BASE, LDO_SIZE, 11 },
  { "pm8150 clk", SID_PM8150_CLOCKS, CLOCK_BASE, 0x100, 16 }
};

// Type, subtype, status, voltage, mode, enable
static const unsigned char  mRailRegisters[] = { 0x04, 0x05, 0x08, 0x09, 0x0A, 0x0B, 0x40, 0x41, 0x44, 0x45, 0x46 };

// smpa6, smpa4, smpa5, smpc8, ldoa5, ldoa9.  The addresses are from the command DB dump of this phone.
static const CHIP_RAIL  mChipRails[] = {
  { SID_PM8150, SMPS_BASE + 5 * SMPS_SIZE, 950, 0x40200 }, { SID_PM8150, SMPS_BASE + 3 * SMPS_SIZE, 1800, 0x40000 },
  { SID_PM8150, SMPS_BASE + 4 * SMPS_SIZE, 1900, 0x40100 }, { SID_PM8150L, SMPS_BASE + 7 * SMPS_SIZE, 1350, 0x40400 },
  { SID_PM8150, LDO_BASE + 4 * LDO_SIZE, 880, 0x41800 }, { SID_PM8150, LDO_BASE + 8 * LDO_SIZE, 1200, 0x41B00 }
};

static const TCS_LAYOUT  mLayout27 = { 20, 0x14, 0x1C, 0x30, 0x34, 0x38, 0x3C };
static const TCS_LAYOUT  mLayout30 = { 24, 0x24, 0x2C, 0x34, 0x38, 0x3C, 0x40 };

// PCIe power domain and clocks, reference clocks, votes, bus translation units
static const unsigned int  mGcc[] = {
  0x6B004, 0x6B010, 0x6B014, 0x6B01C, 0x6B024, 0x6B028, 0x6B02C, 0x6B038, 0x6B03C, 0x6F004, 0x6F014, 0x6F018, 0x6F02C,
  0x52008, 0x8C004, 0x8D058, 0x9000C
};
// Bluetooth UART, WLAN_EN, BT_EN, PERST#, CLKREQ#, WAKE#, SW_CTRL
static const unsigned int  mPins[] = { 16, 17, 18, 19, 20, 21, 79, 80, 81, 124 };

static unsigned int
FindApid (
  unsigned int  Sid,
  unsigned int  Address
  )
{
  unsigned int  Peripheral = (Sid << 8) | (Address >> 8);
  unsigned int  Count = PowerRead (ARB_CORE + ARB_FEATURES) & 0x7FFU;
  unsigned int  Map;
  unsigned int  I;

  if ((Count == 0) || (Count > ARB_MAX_APIDS)) {
    Count = ARB_MAX_APIDS;
  }
  for (I = 0; I < Count; I++) {
    Map = PowerRead (ARB_CORE + ARB_APID_MAP + I * 4);
    if ((Map != 0) && (((Map >> 8) & 0xFFFU) == Peripheral)) {
      return I;
    }
  }
  return NO_APID;
}

static unsigned int
PmicRead (
  unsigned int  Apid,
  unsigned int  Register
  )
{
  unsigned int  Channel = ARB_OBSERVER + Apid * ARB_CHANNEL_SIZE;
  unsigned int  Status;
  unsigned int  I;

  PowerWrite (Channel + ARB_CMD, ARB_EXT_READL | (Register << 4));
  for (I = 0; I < ARB_TIMEOUT_US; I++) {
    Status = PowerRead (Channel + ARB_STATUS);
    if ((Status & ARB_DONE) != 0) {
      return ((Status & ARB_ERRORS) == 0) ? (PowerRead (Channel + ARB_READ_DATA) & 0xFFU) : NO_VALUE;
    }
    PowerDelayUs (1);
  }
  return NO_VALUE;
}

static void
DumpRails (
  const RAIL_GROUP  *Group
  )
{
  unsigned int  Values[COUNT (mRailRegisters)];
  unsigned int  Apid;
  unsigned int  I;
  unsigned int  J;

  for (I = 0; I < Group->Count; I++) {
    Apid = FindApid (Group->Sid, Group->Base + I * Group->Size);
    if (Apid == NO_APID) {
      continue;
    }
    for (J = 0; J < COUNT (mRailRegisters); J++) {
      Values[J] = PmicRead (Apid, mRailRegisters[J]);
    }
    PowerLog (Group->Name, I + 1, Values, COUNT (mRailRegisters));
  }
}

static const TCS_LAYOUT *
TcsLayout (
  void
  )
{
  unsigned int  Major = (PowerRead (RSC_BASE) >> 16) & 0xFFU;

  if ((Major == 0) || (Major > 3)) {
    return 0;
  }
  return (Major == 3) ? &mLayout30 : &mLayout27;
}

/** The requests stored in the power controller's mailboxes: what was asked last, and what applies in deep sleep. **/
static void
DumpRequests (
  void
  )
{
  const TCS_LAYOUT  *Layout = TcsLayout ();
  unsigned int      Values[2];
  unsigned int      Base;
  unsigned int      Command;
  unsigned int      I;
  unsigned int      J;

  if (Layout == 0) {
    PowerLog ("no rsc", 0, Values, 0);
    return;
  }
  for (I = 0; I < TCS_COUNT; I++) {
    Base      = TCS_BASE + I * TCS_SIZE;
    Values[0] = PowerRead (Base + Layout->Control);
    Values[1] = PowerRead (Base + Layout->Enable);
    PowerLog ("tcs", I, Values, 2);
    for (J = 0; J < TCS_COMMANDS; J++) {
      Command   = Base + J * Layout->Stride;
      Values[0] = PowerRead (Command + Layout->Address);
      Values[1] = PowerRead (Command + Layout->Data);
      if ((Values[0] | Values[1]) != 0) {
        PowerLog ("  cmd", J, Values, 2);
      }
    }
  }
}

void
PowerDump (
  void
  )
{
  unsigned int  Values[2];
  unsigned int  I;

  for (I = 0; I < COUNT (mGcc); I++) {
    Values[0] = PowerRead (GCC_BASE + mGcc[I]);
    PowerLog ("gcc", mGcc[I], Values, 1);
  }
  for (I = 0; I < COUNT (mPins); I++) {
    Values[0] = PowerRead (TLMM_NORTH + mPins[I] * TLMM_PIN_SIZE);
    Values[1] = PowerRead (TLMM_NORTH + mPins[I] * TLMM_PIN_SIZE + 4);
    PowerLog ("pin", mPins[I], Values, 2);
  }
  DumpRequests ();
  for (I = 0; I < COUNT (mGroups); I++) {
    DumpRails (&mGroups[I]);
  }
}

/** A supply that cannot be read counts as fine: never change what is not known. **/
static int
RailIsLow (
  const CHIP_RAIL  *Rail
  )
{
  unsigned int  Apid = FindApid (Rail->Sid, Rail->Base);
  unsigned int  Type;
  unsigned int  Low;
  unsigned int  High;
  unsigned int  Enable;

  if (Apid == NO_APID) {
    return 0;
  }
  Type   = PmicRead (Apid, RAIL_TYPE);
  Low    = PmicRead (Apid, RAIL_VSET_LOW);
  High   = PmicRead (Apid, RAIL_VSET_HIGH);
  Enable = PmicRead (Apid, RAIL_ENABLE);
  if ((Type == NO_VALUE) || (Type == 0) || (Low == NO_VALUE) || (High == NO_VALUE) || (Enable == NO_VALUE)) {
    return 0;
  }
  return ((Enable & RAIL_ENABLED) == 0) || (((High << 8) | Low) < Rail->Millivolt);
}

unsigned int
PowerCountLowRails (
  void
  )
{
  unsigned int  Low = 0;
  unsigned int  I;

  for (I = 0; I < COUNT (mChipRails); I++) {
    if (RailIsLow (&mChipRails[I])) {
      PowerLog ("low supply", mChipRails[I].Resource, &mChipRails[I].Millivolt, 1);
      Low++;
    }
  }
  return Low;
}

static void
WriteAndWait (
  unsigned int  Address,
  unsigned int  Value
  )
{
  unsigned int  I;

  PowerWrite (Address, Value);
  for (I = 0; (I < 1000) && (PowerRead (Address) != Value); I++) {
    PowerDelayUs (1);
  }
}

/** One request to the power controller, for now (not for sleep).  Returns 1 if it answered. **/
static int
Request (
  const TCS_LAYOUT  *Layout,
  unsigned int      Tcs,
  unsigned int      Resource,
  unsigned int      Data
  )
{
  unsigned int  Base = TCS_BASE + Tcs * TCS_SIZE;
  unsigned int  Control;
  unsigned int  I;
  int           Done = 0;

  WriteAndWait (Base + Layout->Enable, 0);
  PowerWrite (Base + Layout->MsgId, CMD_WRITE);
  PowerWrite (Base + Layout->Address, Resource);
  PowerWrite (Base + Layout->Data, Data);
  PowerWrite (Base + Layout->Enable, 1);

  Control = PowerRead (Base + Layout->Control) & ~TCS_AMC_TRIGGER;
  WriteAndWait (Base + Layout->Control, Control);
  WriteAndWait (Base + Layout->Control, Control & ~TCS_AMC_ENABLE);
  WriteAndWait (Base + Layout->Control, TCS_AMC_ENABLE);
  PowerWrite (Base + Layout->Control, TCS_AMC_ENABLE | TCS_AMC_TRIGGER);
  for (I = 0; (I < VOTE_TIMEOUT_US) && !Done; I++) {
    Done = ((PowerRead (TCS_BASE + TCS_IRQ_STATUS) & (1U << Tcs)) != 0) ||
           ((PowerRead (Base + Layout->Status) & CMD_COMPLETE) != 0);
    PowerDelayUs (1);
  }
  Control = PowerRead (Base + Layout->Control) & ~TCS_AMC_TRIGGER;
  WriteAndWait (Base + Layout->Control, Control);
  WriteAndWait (Base + Layout->Control, Control & ~TCS_AMC_ENABLE);
  PowerWrite (Base + Layout->Enable, 0);
  PowerWrite (TCS_BASE + TCS_IRQ_CLEAR, 1U << Tcs);
  return Done;
}

unsigned int
PowerRestoreLowRails (
  void
  )
{
  const TCS_LAYOUT  *Layout = TcsLayout ();
  unsigned int      Restored = 0;
  unsigned int      Tcs;
  unsigned int      Base;
  unsigned int      I;

  if (Layout == 0) {
    return 0;
  }
  for (Tcs = 0; Tcs < TCS_ACTIVE_COUNT; Tcs++) {
    Base = TCS_BASE + Tcs * TCS_SIZE;
    if ((PowerRead (Base + Layout->Enable) == 0) && ((PowerRead (Base + Layout->Control) & TCS_AMC_TRIGGER) == 0)) {
      break;
    }
  }
  if (Tcs == TCS_ACTIVE_COUNT) {
    return 0;                                    // somebody else is talking to the power controller
  }
  PowerWrite (TCS_BASE + TCS_IRQ_CLEAR, 1U << Tcs);
  for (I = 0; I < COUNT (mChipRails); I++) {
    if (RailIsLow (&mChipRails[I]) && Request (Layout, Tcs, mChipRails[I].Resource, mChipRails[I].Millivolt) &&
        Request (Layout, Tcs, mChipRails[I].Resource + 4, 1)) {
      Restored++;
    }
  }
  PowerDelayUs (RAIL_SETTLE_US);
  return Restored;
}
