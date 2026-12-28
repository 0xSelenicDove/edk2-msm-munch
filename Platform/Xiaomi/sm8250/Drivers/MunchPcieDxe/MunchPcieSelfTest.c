/** @file
  Firmware download self-test for the QCA6390, independent of Windows.

  The Windows driver stops at "MHIDownloadSBL: ERROR - image transfer failed", error 0xEF110000, and that
  code is not documented.  The same download from here works, also with Windows' size (256 KB), address
  (0xFFE34000), message interrupts, reset steps and timing, and the loaded code then starts.  So the test runs twice:
  before the operating system starts, and once more at the end of ExitBootServices, when the other firmware drivers
  have dropped their power and clock requests.

  Do not add a case that removes the chip's SMMU entry: that froze the phone until its watchdog reset it.

  Sequences: mainline Linux ath11k_pci_sw_reset (ath11k/pci.c) and mhi_fw_load_bhi (bus/mhi/host/boot.c), and the
  register writes of the Windows driver 1.0.1700 with the timing of its own trace.
  The images are read from the ESP and are not part of this repository.
**/

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/SimpleFileSystem.h>

#include "MunchPcieSelfTest.h"
#include "MunchPcieSmmu.h"
#include "MunchPowerDump.h"
#include "MunchChipCycle.h"

#define WINDOWS_IMAGE           L"\\munch-repair\\wlan-1700\\wlanfw20.mbn"

#define LOAD_SIZE               0x80000U         // the buffer holds what Linux would announce
#define WINDOWS_LOAD_SIZE       0x40000U         // the Windows driver announces 256 KB
#define WINDOWS_ADDRESS         0xFFE34000U      // where Windows puts the image
#define START_TIMEOUT_MS        1000U            // for the loaded code to report in
#define HANDOVER_HOLD_US        10000000U        // for a photo of the result
#define WINDOWS_BAR             0x63F00000U      // where Windows puts the registers of the chip
#define LOAD_TIMEOUT_MS         1000U
#define PBL_TIMEOUT_MS          500U

// PCI config space
#define CFG_COMMAND             0x04U
#define CMD_MEMORY              BIT1
#define CMD_BUS_MASTER          BIT2
#define CMD_INTX_OFF            BIT10
#define CFG_BAR0                0x10U
#define CFG_BAR1                0x14U
#define CFG_LINK_CONTROL        0x80U
#define LINK_COMMON_CLOCK       BIT6
#define CFG_POWER               0x44U
#define POWER_MASK              0x7FFFU          // without the PME status, cleared by writing 1
#define POWER_D3                0x3U
#define SLEEP_US                1000000U
#define WAKE_US                 20000U
#define CFG_DEVCTL_STATUS       0x78U            // PCIe capability is at 0x70 in both devices
#define DRIVER_HOT_RST_US       100000U          // the Windows driver waits this long after CHIP_HOT_RST
#define DEVSTATUS_ERRORS        0x000F0000U
#define CFG_EXT_CAP             0x100U
#define EXT_CAP_AER             0x0001U
#define AER_UNCORRECTABLE       0x04U
#define AER_CORRECTABLE         0x10U

// MSI capability of the chip: 32-bit address, per-vector mask
#define CFG_MSI                 0x50U
#define CFG_MSI_ADDRESS         0x54U
#define CFG_MSI_DATA            0x58U
#define CFG_MSI_MASK            0x5CU
#define MSI_CAP_ID              0x05U
#define MSI_ENABLE              BIT16
#define MSI_16_VECTORS          0x00400000U
#define MSI_VECTORS_MASK        0x00700000U

// Message interrupts arrive as shared interrupts of the GIC
#define GICD_BASE               0x17A00000U
#define GICD_CLRSPI_NSR         0x48U
#define GICD_ISPENDR            0x200U
#define GICD_ICPENDR            0x280U
#define MSI_TARGET              0x17A10040U
#define MSI_COUNT               16U
#define MSI_BASE                832U             // what our MADT makes Windows use

// Chip registers.  Offsets from 0x80000 up go through a 512 KB window.
#define CHIP_WINDOW_SELECT      0x310CU
#define CHIP_WINDOW_ENABLE      BIT30
#define CHIP_WINDOW_START       0x80000U
#define CHIP_WINDOW_MASK        0x7FFFFU
#define CHIP_GLOBAL_RESET       0x3008U
#define CHIP_PRE_ARES_TIMER     0x01E40270U
#define CHIP_PRE_ARES_MHI_RESET BIT31
#define CHIP_HOT_RST            0x01E402BCU
#define CHIP_HOT_RST_VAL        0x10U
#define CHIP_LTSSM              0x01E081B0U
#define CHIP_LTSSM_VALUE        0x111U
#define CHIP_INT_ALL_CLEAR      0x01E08228U
#define CHIP_QFPROM_PWR_CTRL    0x01F8031CU
#define CHIP_VDD4BLOW           0x4U
#define CHIP_COOKIE             0x01F80500U
#define CHIP_WARM_SW_ENTRY      0x01F80504U
#define CHIP_DEBUG_2            0x01F80508U      // cleared by the Windows driver, purpose unknown
#define CHIP_RESET_CAUSE        0x01F8060CU
#define MHI_BHIOFF              0x28U
#define MHI_CTRL                0x38U
#define MHI_CTRL_RESET          BIT1
#define MHI_STATUS              0x48U
#define CHIP_DUMP_SIZE          0x300U           // MHI and BHI registers, without the doorbells behind them

// Boot ROM download interface, offsets from MHI_BHIOFF
#define BHI_IMGADDR_LOW         0x08U
#define BHI_IMGADDR_HIGH        0x0CU
#define BHI_IMGSIZE             0x10U
#define BHI_IMGTXDB             0x18U
#define BHI_INTVEC              0x20U
#define BHI_EXECENV             0x28U
#define BHI_STATUS              0x2CU
#define BHI_ERRCODE             0x30U
#define BHI_ERRDBG1             0x34U
#define BHI_ERRDBG2             0x38U
#define BHI_ERRDBG3             0x3CU
#define BHI_STATUS_SHIFT        30
#define BHI_DONE                2U
#define BHIE_CLEAR_START        0x184U           // the Windows driver clears seven registers from here on
#define BHIE_CLEAR_COUNT        7U
#define EXECENV_BOOT_ROM        0U

typedef struct {
  BOOLEAN  Ran;
  UINT32   Status;
  UINT32   Error;
  UINT32   Debug1;
  UINT32   IntVec;                               // what the chip held before the download
  UINT32   Ms;
} LOAD_RESULT;

typedef struct {
  UINT32  Offset;
  UINT32  Value;
  UINT32  Mask;                                  // without the status bits that are cleared by writing 1
} CFG_SETTING;

typedef struct {
  UINT32  Offset;
  UINT32  Value;
  UINT32  Mask;
} CHIP_SETTING;

// Clock source and oscillator detection of the chip's PCIe PHY, as the Windows driver and Linux (ath11k) set them.
// They survive the resets of the chip, only a power cycle brings the defaults back.
STATIC CONST CHIP_SETTING  mDriverLink[] = {
  { 0x01E0C0ACU, 0x10U, 0xFFFFFFFFU }, { 0x01E0C628U, 0x02U, 0xFFU }, { 0x01E0C62CU, 0x52U, 0xFFU },
  { 0x01E0C634U, 0xFFU, 0xFFU }
};

// How much of the Windows driver's start-up comes before the download
typedef enum {
  StartUpNone,
  StartUpReset,                                  // hot reset bit, 100 ms, MHI host reset: before the chip reset
  StartUpResetAndLink                            // and mDriverLink
} START_UP;

// Header of the root port as munchpeek found it in Windows: command, bus numbers, I/O, memory, prefetchable window
STATIC CONST CFG_SETTING  mWindowsPort[] = {
  { 0x04, 0x00000407U, 0x0000FFFFU }, { 0x18, 0x00010100U, 0xFFFFFFFFU }, { 0x1C, 0x000000F0U, 0x0000FFFFU },
  { 0x20, 0x63F06030U, 0xFFFFFFFFU }, { 0x24, 0x0001FFF1U, 0xFFFFFFFFU }
};

// Registers the Windows driver sets to 0 before it resets the chip, in its order
STATIC CONST UINT16  mDriverClears[] = {
  0x58, 0x60, 0x68, 0x70, 0x74, 0x10, 0x5C, 0x58, 0x64, 0x60, 0x6C, 0x68, 0x84, 0x9C, 0x80, 0x98, 0x8C, 0xA4, 0x88, 0xA0
};
STATIC CONST UINT16  mDriverClearsLast[] = { 0x360, 0x368, 0x394, 0x39C };

#define RUN_AFTER_SLEEP         (StartUpResetAndLink + 1)
#define RUN_AFTER_CYCLE         (StartUpResetAndLink + 2)
#define RUN_HIGH_NARROW         (StartUpResetAndLink + 3)
#define RUN_HIGH_WIDE           (StartUpResetAndLink + 4)
#define HIGH_MEMORY_LAST        0x1FFFFFFFFULL    // of what the memory map gives to UEFI
#define HANDOVER_SESSION        8U

STATIC LOAD_RESULT  mResults[RUN_HIGH_WIDE + 1];   // of the runs before the operating system starts
STATIC UINT32       mTestBar;
STATIC UINT32       mBar;
STATIC UINT32       mPortBefore[ARRAY_SIZE (mWindowsPort)];
STATIC UINT32       mLinkControlBefore;
STATIC BOOLEAN      mLikeWindows;
STATIC BOOLEAN      mHandover;
STATIC UINT32       mBhi;
STATIC UINT32       mRpCfg;
STATIC UINT32       mEpCfg;
STATIC UINT8        *mHandoverBuffer;
STATIC UINT8        *mHandoverImage;
STATIC EFI_EVENT    mHandoverEvent;

STATIC
UINT32
ChipAddress (
  IN UINT32  Offset
  )
{
  if (Offset < CHIP_WINDOW_START) {
    return mBar + Offset;
  }
  MmioWrite32 (mBar + CHIP_WINDOW_SELECT, CHIP_WINDOW_ENABLE | ((Offset >> 19) & 0x3FU));
  MmioRead32 (mBar + CHIP_WINDOW_SELECT);
  return mBar + CHIP_WINDOW_START + (Offset & CHIP_WINDOW_MASK);
}

STATIC
UINT32
ChipRead (
  IN UINT32  Offset
  )
{
  return MmioRead32 (ChipAddress (Offset));
}

STATIC
VOID
ChipWrite (
  IN UINT32  Offset,
  IN UINT32  Value
  )
{
  MmioWrite32 (ChipAddress (Offset), Value);
}

/** Bring the chip back to its boot ROM.  FALSE if it does not get there. **/
STATIC
BOOLEAN
ChipReset (
  VOID
  )
{
  UINT32  Ms;
  UINT32  Env;

  ChipWrite (CHIP_HOT_RST, ChipRead (CHIP_HOT_RST) | CHIP_HOT_RST_VAL);
  MicroSecondDelay (5000);
  ChipWrite (CHIP_INT_ALL_CLEAR, 0xFFFFFFFFU);
  ChipWrite (CHIP_QFPROM_PWR_CTRL, ChipRead (CHIP_QFPROM_PWR_CTRL) & ~CHIP_VDD4BLOW);
  ChipWrite (CHIP_WARM_SW_ENTRY, 0);
  MicroSecondDelay (10000);
  ChipRead (CHIP_RESET_CAUSE);                   // cleared by reading

  ChipWrite (CHIP_GLOBAL_RESET, ChipRead (CHIP_GLOBAL_RESET) | BIT0);
  ChipRead (CHIP_GLOBAL_RESET);
  MicroSecondDelay (10000);
  ChipWrite (CHIP_GLOBAL_RESET, ChipRead (CHIP_GLOBAL_RESET) & ~(UINT32)BIT0);
  ChipRead (CHIP_GLOBAL_RESET);
  MicroSecondDelay (10000);
  ChipWrite (MHI_CTRL, MHI_CTRL_RESET);
  MicroSecondDelay (50000);

  mBhi = ChipRead (MHI_BHIOFF);
  if ((mBhi == 0) || (mBhi >= CHIP_WINDOW_START)) {
    Log (L"    reset: bad bhi offset %08x\r\n", mBhi);
    return FALSE;
  }
  Env = 0xFFFFFFFFU;
  for (Ms = 0; Ms < PBL_TIMEOUT_MS; Ms++) {
    Env = ChipRead (mBhi + BHI_EXECENV);
    if (Env == EXECENV_BOOT_ROM) {
      return TRUE;
    }
    MicroSecondDelay (1000);
  }
  Log (L"    reset: no boot rom, env %08x mhi status %08x\r\n", Env, ChipRead (MHI_STATUS));
  return FALSE;
}

/** The Windows driver clears these twice: before the reset and after it. **/
STATIC
VOID
DriverClearDebug (
  VOID
  )
{
  ChipRead (CHIP_COOKIE);
  ChipRead (CHIP_WARM_SW_ENTRY);
  ChipWrite (CHIP_WARM_SW_ENTRY, 0);
  MicroSecondDelay (10000);
  ChipRead (CHIP_WARM_SW_ENTRY);
  ChipWrite (CHIP_DEBUG_2, 0);
  ChipRead (CHIP_RESET_CAUSE);
}

/** The chip registers the Windows driver sets when it starts. **/
STATIC
VOID
LogDriverRegisters (
  VOID
  )
{
  Log (L"    ltssm %08x hot rst %08x pre ares %08x qfprom %08x\r\n", ChipRead (CHIP_LTSSM), ChipRead (CHIP_HOT_RST),
       ChipRead (CHIP_PRE_ARES_TIMER), ChipRead (CHIP_QFPROM_PWR_CTRL));
  Log (L"    link %08x %08x %08x %08x\r\n", ChipRead (mDriverLink[0].Offset), ChipRead (mDriverLink[1].Offset),
       ChipRead (mDriverLink[2].Offset), ChipRead (mDriverLink[3].Offset));
}

/** The chip part of the Windows driver's MHIInit, in its order. **/
STATIC
VOID
DriverStartUp (
  IN START_UP  StartUp
  )
{
  UINTN   I;
  UINT32  Value;

  if (StartUp == StartUpNone) {
    return;
  }
  if (ChipRead (CHIP_LTSSM) != CHIP_LTSSM_VALUE) {
    ChipWrite (CHIP_LTSSM, CHIP_LTSSM_VALUE);
  }
  ChipWrite (CHIP_HOT_RST, ChipRead (CHIP_HOT_RST) | CHIP_HOT_RST_VAL);
  ChipRead (CHIP_HOT_RST);
  MicroSecondDelay (DRIVER_HOT_RST_US);
  ChipWrite (CHIP_QFPROM_PWR_CTRL, ChipRead (CHIP_QFPROM_PWR_CTRL) & ~CHIP_VDD4BLOW);
  ChipWrite (CHIP_PRE_ARES_TIMER, ChipRead (CHIP_PRE_ARES_TIMER) | CHIP_PRE_ARES_MHI_RESET);
  if (StartUp != StartUpResetAndLink) {
    return;
  }
  for (I = 0; I < ARRAY_SIZE (mDriverLink); I++) {
    Value = ChipRead (mDriverLink[I].Offset);
    if ((Value & mDriverLink[I].Mask) != mDriverLink[I].Value) {
      ChipWrite (mDriverLink[I].Offset, (Value & ~mDriverLink[I].Mask) | mDriverLink[I].Value);
    }
  }
}

/** What the Windows driver does right before a download: no check that the boot ROM is ready. **/
STATIC
VOID
ChipResetLikeDriver (
  VOID
  )
{
  UINT32  Reset;
  UINTN   I;

  ChipWrite (CHIP_PRE_ARES_TIMER, ChipRead (CHIP_PRE_ARES_TIMER) | CHIP_PRE_ARES_MHI_RESET);
  for (I = 0; I < BHIE_CLEAR_COUNT; I++) {
    ChipWrite (mBhi + BHIE_CLEAR_START + (UINT32)I * 4, 0);
  }
  for (I = 0; I < ARRAY_SIZE (mDriverClears); I++) {
    ChipWrite (mDriverClears[I], 0);
  }
  DriverClearDebug ();
  for (I = 0; I < ARRAY_SIZE (mDriverClearsLast); I++) {
    ChipWrite (mDriverClearsLast[I], 0);
  }

  Reset = ChipRead (CHIP_GLOBAL_RESET);
  ChipWrite (CHIP_GLOBAL_RESET, Reset | BIT0);
  MicroSecondDelay (50000);
  ChipWrite (CHIP_GLOBAL_RESET, Reset & ~(UINT32)BIT0);
  MicroSecondDelay (20000);
  ChipRead (CHIP_GLOBAL_RESET);

  ChipRead (MHI_STATUS);
  ChipWrite (MHI_CTRL, MHI_CTRL_RESET);
  MicroSecondDelay (10000);
  DriverClearDebug ();
  ChipRead (mBhi + BHI_EXECENV);
}

/** Offset of the Advanced Error Reporting capability, 0 if there is none. **/
STATIC
UINT32
AerOffset (
  IN UINT32  Cfg
  )
{
  UINT32  Offset;
  UINT32  Header;
  UINT32  Guard;

  Offset = CFG_EXT_CAP;
  for (Guard = 0; (Guard < 32) && (Offset >= CFG_EXT_CAP); Guard++) {
    Header = MmioRead32 (Cfg + Offset);
    if ((Header == 0) || (Header == 0xFFFFFFFFU)) {
      return 0;
    }
    if ((Header & 0xFFFFU) == EXT_CAP_AER) {
      return Offset;
    }
    Offset = (Header >> 20) & 0xFFCU;
  }
  return 0;
}

STATIC
VOID
PcieErrorsClear (
  IN UINT32  Cfg
  )
{
  UINT32  Aer;

  MmioWrite32 (Cfg + CFG_DEVCTL_STATUS, (MmioRead32 (Cfg + CFG_DEVCTL_STATUS) & 0xFFFFU) | DEVSTATUS_ERRORS);
  Aer = AerOffset (Cfg);
  if (Aer != 0) {
    MmioWrite32 (Cfg + Aer + AER_UNCORRECTABLE, 0xFFFFFFFFU);
    MmioWrite32 (Cfg + Aer + AER_CORRECTABLE, 0xFFFFFFFFU);
  }
}

STATIC
VOID
PcieErrorsLog (
  IN CONST CHAR16  *Name,
  IN UINT32        Cfg
  )
{
  UINT32  Aer;

  Aer = AerOffset (Cfg);
  Log (L"    %s devsta %04x aer u %08x c %08x\r\n", Name, MmioRead32 (Cfg + CFG_DEVCTL_STATUS) >> 16,
       (Aer != 0) ? MmioRead32 (Cfg + Aer + AER_UNCORRECTABLE) : 0,
       (Aer != 0) ? MmioRead32 (Cfg + Aer + AER_CORRECTABLE) : 0);
}

/** First LOAD_SIZE bytes of a file on the ESP, or NULL.  Free with FreePool. **/
STATIC
UINT8 *
ReadImage (
  IN CHAR16  *Path
  )
{
  EFI_HANDLE                       *Handles;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  UINTN                            Count;
  UINTN                            I;
  UINTN                            Size;
  UINT8                            *Image;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    return NULL;
  }
  Image = NULL;
  for (I = 0; (I < Count) && (Image == NULL); I++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }
    if (!EFI_ERROR (Root->Open (Root, &File, Path, EFI_FILE_MODE_READ, 0))) {
      Image = AllocateZeroPool (LOAD_SIZE);
      Size  = LOAD_SIZE;
      if ((Image != NULL) && (EFI_ERROR (File->Read (File, &Size, Image)) || (Size != LOAD_SIZE))) {
        FreePool (Image);
        Image = NULL;
      }
      File->Close (File);
    }
    Root->Close (Root);
  }
  FreePool (Handles);
  Log (L"  %s: %a\r\n", Path, (Image != NULL) ? "read" : "NOT FOUND");
  return Image;
}

/** 16 bits, one per message interrupt from Base on: which of them have arrived. **/
STATIC
UINT32
MsiPending (
  IN UINT32  Base
  )
{
  return (MmioRead32 (GICD_BASE + GICD_ISPENDR + (Base / 32) * 4) >> (Base % 32)) & 0xFFFFU;
}

STATIC
VOID
MsiClear (
  IN UINT32  Base
  )
{
  UINT32  I;

  for (I = 0; I < MSI_COUNT; I++) {
    MmioWrite32 (GICD_BASE + GICD_CLRSPI_NSR, Base + I);
  }
  MmioWrite32 (GICD_BASE + GICD_ICPENDR + (Base / 32) * 4, 0xFFFFU << (Base % 32));
}

/** Message interrupts of the chip on (first number Base) or off (Base 0). **/
STATIC
VOID
MsiSetup (
  IN UINT32  Base
  )
{
  UINT32  Control;

  Control = MmioRead32 (mEpCfg + CFG_MSI);
  if ((Control & 0xFFU) != MSI_CAP_ID) {
    Log (L"    no msi capability: %08x\r\n", Control);
    return;
  }
  Control &= ~(MSI_ENABLE | MSI_VECTORS_MASK);
  MmioWrite32 (mEpCfg + CFG_MSI, Control);
  if (Base == 0) {
    return;
  }
  MsiClear (Base);
  MmioWrite32 (mEpCfg + CFG_MSI_ADDRESS, MSI_TARGET);
  MmioWrite32 (mEpCfg + CFG_MSI_DATA, Base);
  MmioWrite32 (mEpCfg + CFG_MSI_MASK, 0);
  MmioWrite32 (mEpCfg + CFG_MSI, Control | MSI_16_VECTORS | MSI_ENABLE);
}

STATIC
VOID
LogLink (
  VOID
  )
{
  Log (L"    msi %08x %08x %08x devctl rp %04x chip %04x\r\n", MmioRead32 (mEpCfg + CFG_MSI),
       MmioRead32 (mEpCfg + CFG_MSI_ADDRESS), MmioRead32 (mEpCfg + CFG_MSI_DATA),
       MmioRead32 (mRpCfg + CFG_DEVCTL_STATUS) & 0xFFFFU, MmioRead32 (mEpCfg + CFG_DEVCTL_STATUS) & 0xFFFFU);
}

STATIC
VOID
FillBuffer (
  IN UINT8        *Buffer,
  IN CONST UINT8  *Image
  )
{
  CopyMem (Buffer, Image, LOAD_SIZE);
  WriteBackInvalidateDataCacheRange (Buffer, LOAD_SIZE);
  MemoryFence ();
}

/** What the chip holds after a download, for a comparison with munchpeek's log from Windows. **/
STATIC
VOID
DumpChip (
  VOID
  )
{
  UINT32  Offset;
  UINT32  Value;

  for (Offset = 0; Offset < CHIP_DUMP_SIZE; Offset += 4) {
    Value = ChipRead (Offset);
    if (Value != 0) {
      Log (L"    bar %03x = %08x\r\n", Offset, Value);
    }
  }
}

/** Ring the doorbell and wait for the boot ROM's verdict.  Same register order as the Windows driver. **/
STATIC
LOAD_RESULT
Download (
  IN UINT64  Address,
  IN UINT32  Size,
  IN UINT32  Session
  )
{
  LOAD_RESULT  Result;

  Result.IntVec = ChipRead (mBhi + BHI_INTVEC);  // the driver never writes it
  ChipWrite (mBhi + BHI_STATUS, 0);
  ChipWrite (mBhi + BHI_IMGADDR_HIGH, (UINT32)(Address >> 32));
  ChipWrite (mBhi + BHI_IMGADDR_LOW, (UINT32)Address);
  ChipWrite (mBhi + BHI_IMGSIZE, Size);
  ChipWrite (mBhi + BHI_IMGTXDB, Session);

  Result.Ran = TRUE;
  for (Result.Ms = 0; Result.Ms < LOAD_TIMEOUT_MS; Result.Ms++) {
    Result.Status = ChipRead (mBhi + BHI_STATUS) >> BHI_STATUS_SHIFT;
    if (Result.Status != 0) {
      break;
    }
    MicroSecondDelay (1000);
  }
  Result.Error  = ChipRead (mBhi + BHI_ERRCODE);
  Result.Debug1 = ChipRead (mBhi + BHI_ERRDBG1);
  return Result;
}

/** After a good download the chip runs the new code, which reports itself in EXECENV. **/
STATIC
VOID
LogStart (
  VOID
  )
{
  UINT32  Env;
  UINT32  Ms;

  for (Ms = 0; Ms < START_TIMEOUT_MS; Ms++) {
    Env = ChipRead (mBhi + BHI_EXECENV);
    if (Env != EXECENV_BOOT_ROM) {
      break;
    }
    MicroSecondDelay (1000);
  }
  Log (L"    env %08x after %u ms, mhi status %08x cookie %08x entry %08x\r\n", Env, Ms, ChipRead (MHI_STATUS),
       ChipRead (CHIP_COOKIE), ChipRead (CHIP_WARM_SW_ENTRY));
}

STATIC
CONST CHAR8 *
Verdict (
  IN CONST LOAD_RESULT  *Result
  )
{
  if (!Result->Ran) {
    return "not run";
  }
  if (Result->Status == BHI_DONE) {
    return "LOADED";
  }
  return (Result->Status == 0) ? "no answer" : "refused";
}

STATIC
LOAD_RESULT
RunOnce (
  IN CONST CHAR16  *Name,
  IN UINT32        Session,
  IN START_UP      StartUp,
  IN UINT8         *Buffer,
  IN CONST UINT8   *Image
  )
{
  LOAD_RESULT  Result;

  ZeroMem (&Result, sizeof (Result));
  Log (L"  test %u: %s @%lx\r\n", Session, Name, (UINT64)(UINTN)Buffer);
  LogFlush ();
  if (!ChipReset ()) {
    return Result;
  }
  FillBuffer (Buffer, Image);
  MsiSetup (MSI_BASE);
  LogLink ();
  PcieErrorsClear (mRpCfg);
  PcieErrorsClear (mEpCfg);
  SmmuFaultsClear ();
  LogDriverRegisters ();
  LogFlush ();
  DriverStartUp (StartUp);
  LogDriverRegisters ();
  if (Session == 1) {
    PowerDump ();                                // for a comparison with munchload's log from Windows
  }
  LogFlush ();
  ChipResetLikeDriver ();
  Result = Download ((UINT64)(UINTN)Buffer, WINDOWS_LOAD_SIZE, Session);

  Log (L"    %a after %u ms: err %08x dbg %08x %08x %08x intvec %08x\r\n", Verdict (&Result), Result.Ms,
       Result.Error, Result.Debug1, ChipRead (mBhi + BHI_ERRDBG2), ChipRead (mBhi + BHI_ERRDBG3), Result.IntVec);
  SmmuFaultsLog ();
  PcieErrorsLog (L"root port", mRpCfg);
  PcieErrorsLog (L"chip     ", mEpCfg);
  if (!mHandover) {
    DumpChip ();                                 // too long for the screen
  }
  if (Result.Status == BHI_DONE) {
    LogStart ();
  }
  Log (L"    interrupts arrived: %04x\r\n", MsiPending (MSI_BASE));
  MsiSetup (0);
  MsiClear (MSI_BASE);
  LogFlush ();
  return Result;
}

/** Set up the root port and the link control of the chip as Windows does.  PortRestore undoes it. **/
STATIC
VOID
PortLikeWindows (
  VOID
  )
{
  UINTN  I;

  for (I = 0; I < ARRAY_SIZE (mWindowsPort); I++) {
    mPortBefore[I] = MmioRead32 (mRpCfg + mWindowsPort[I].Offset) & mWindowsPort[I].Mask;
    MmioWrite32 (mRpCfg + mWindowsPort[I].Offset, mWindowsPort[I].Value);
  }
  mLinkControlBefore = MmioRead32 (mEpCfg + CFG_LINK_CONTROL) & 0xFFFFU;
  MmioWrite32 (mEpCfg + CFG_LINK_CONTROL, mLinkControlBefore | LINK_COMMON_CLOCK);
  mLikeWindows = TRUE;
}

STATIC
VOID
PortRestore (
  VOID
  )
{
  UINTN  I;

  if (!mLikeWindows) {
    return;
  }
  if (MmioRead32 (mEpCfg) != 0xFFFFFFFFU) {
    MmioWrite32 (mEpCfg + CFG_LINK_CONTROL, mLinkControlBefore);
  }
  for (I = 0; I < ARRAY_SIZE (mWindowsPort); I++) {
    MmioWrite32 (mRpCfg + mWindowsPort[I].Offset, mPortBefore[I]);
  }
  mLikeWindows = FALSE;
}

STATIC
VOID
ChipEnable (
  VOID
  )
{
  MmioWrite32 (mEpCfg + CFG_BAR0, mBar);
  MmioWrite32 (mEpCfg + CFG_BAR1, 0);
  MmioWrite32 (mEpCfg + CFG_COMMAND, CMD_MEMORY | CMD_BUS_MASTER | CMD_INTX_OFF);
}

/** Give the chip an address for its registers and let it use the bus. **/
STATIC
VOID
ChipOpen (
  IN BOOLEAN  LikeWindows
  )
{
  mBar = LikeWindows ? WINDOWS_BAR : mTestBar;
  if (LikeWindows) {
    PortLikeWindows ();
  }
  ChipEnable ();
  Log (L"  bar0 %08x cmd %08x rp cmd %08x\r\n", MmioRead32 (mEpCfg + CFG_BAR0), MmioRead32 (mEpCfg + CFG_COMMAND),
       MmioRead32 (mRpCfg + CFG_COMMAND));
  Log (L"  rp 18 %08x 1c %08x 20 %08x 24 %08x link rp %08x chip %08x\r\n", MmioRead32 (mRpCfg + 0x18),
       MmioRead32 (mRpCfg + 0x1C), MmioRead32 (mRpCfg + 0x20), MmioRead32 (mRpCfg + 0x24),
       MmioRead32 (mRpCfg + CFG_LINK_CONTROL), MmioRead32 (mEpCfg + CFG_LINK_CONTROL));
}

/** Stop the chip, so its buffer can be used for something else, and leave it as the OS expects it: switched off. **/
STATIC
VOID
ChipClose (
  VOID
  )
{
  if (MmioRead32 (mEpCfg) != 0xFFFFFFFFU) {
    ChipReset ();
    MmioWrite32 (mEpCfg + CFG_COMMAND, 0);
    MmioWrite32 (mEpCfg + CFG_BAR0, 0);
  }
  PortRestore ();
  MicroSecondDelay (10000);
}

/** Windows keeps the chip in D3 while no driver runs it. **/
STATIC
VOID
ChipSleepAndWake (
  VOID
  )
{
  UINT32  Power;

  ChipReset ();                                  // stops the code of the last download
  MmioWrite32 (mEpCfg + CFG_COMMAND, CMD_INTX_OFF);
  Power = MmioRead32 (mEpCfg + CFG_POWER) & POWER_MASK & ~POWER_D3;
  MmioWrite32 (mEpCfg + CFG_POWER, Power | POWER_D3);
  MicroSecondDelay (SLEEP_US);
  Log (L"  asleep: power %08x link %08x\r\n", MmioRead32 (mEpCfg + CFG_POWER), MmioRead32 (mRpCfg + CFG_LINK_CONTROL));
  LogFlush ();
  MmioWrite32 (mEpCfg + CFG_POWER, Power);
  MicroSecondDelay (WAKE_US);
  ChipEnable ();
}

/** What munchload tries in Windows.  FALSE if the chip must not be accessed any more. **/
STATIC
BOOLEAN
ChipOffAndOn (
  VOID
  )
{
  CHIP_CYCLE_RESULT  Result;

  Log (L"  switching the chip off and on\r\n");
  LogFlush ();
  ChipReset ();
  MmioWrite32 (mEpCfg + CFG_COMMAND, CMD_INTX_OFF);
  MmioRead32 (mEpCfg + CFG_COMMAND);
  Result = ChipPowerCycle ();
  Log (L"  result of switching: %u (2 is good)\r\n", (UINT32)Result);
  LogFlush ();
  if (Result != ChipCycleLost) {
    ChipEnable ();
  }
  return Result != ChipCycleLost;
}

/** LOAD_SIZE bytes below (AllocateMaxAddress) or at (AllocateAddress) an address, or NULL. **/
STATIC
UINT8 *
GetBuffer (
  IN EFI_ALLOCATE_TYPE     Type,
  IN EFI_PHYSICAL_ADDRESS  Address
  )
{
  EFI_STATUS  Status;

  Status = gBS->AllocatePages (Type, EfiBootServicesData, EFI_SIZE_TO_PAGES (LOAD_SIZE), &Address);
  if (EFI_ERROR (Status)) {
    Log (L"  no buffer at %lx: %r\r\n", Address, Status);
    return NULL;
  }
  return (UINT8 *)(UINTN)Address;
}

/** The image and a buffer for the chip, where Windows has it if that is free.  FALSE: nothing is allocated. **/
STATIC
BOOLEAN
GetImageAndBuffer (
  OUT UINT8  **Image,
  OUT UINT8  **Buffer
  )
{
  *Image = ReadImage (WINDOWS_IMAGE);
  if (*Image == NULL) {
    return FALSE;
  }
  *Buffer = GetBuffer (AllocateAddress, WINDOWS_ADDRESS);
  if (*Buffer == NULL) {
    *Buffer = GetBuffer (AllocateMaxAddress, MAX_UINT32);
  }
  if (*Buffer == NULL) {
    FreePool (*Image);
    return FALSE;
  }
  return TRUE;
}

STATIC
VOID
FreeImageAndBuffer (
  IN UINT8  *Image,
  IN UINT8  *Buffer
  )
{
  FreePool (Image);
  gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)Buffer, EFI_SIZE_TO_PAGES (LOAD_SIZE));
}

/** A buffer above 4 GB, with the SMMU as it was until now and set up for it.  FALSE if the chip is lost. **/
STATIC
BOOLEAN
TestHighMemory (
  IN CONST UINT8  *Image
  )
{
  UINT8    *Buffer;
  BOOLEAN  Here;

  Buffer = GetBuffer (AllocateMaxAddress, HIGH_MEMORY_LAST);
  if (Buffer == NULL) {
    return TRUE;
  }
  Here = TRUE;
  if ((UINT64)(UINTN)Buffer > MAX_UINT32) {
    SmmuWideAddresses (FALSE);
    mResults[RUN_HIGH_NARROW] = RunOnce (L"above 4 GB, 32-bit bank", 6, StartUpNone, Buffer, Image);
    SmmuWideAddresses (TRUE);
    Here = ChipOffAndOn ();                      // a refused download may spoil the next one
    if (Here) {
      mResults[RUN_HIGH_WIDE] = RunOnce (L"above 4 GB, 64-bit bank", 7, StartUpNone, Buffer, Image);
      ChipReset ();                              // the buffer is given back
    }
  } else {
    Log (L"  no free memory above 4 GB\r\n");
  }
  gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)Buffer, EFI_SIZE_TO_PAGES (LOAD_SIZE));
  return Here;
}

VOID
WifiLoadSelfTest (
  IN UINT32  RpCfg,
  IN UINT32  EpCfg,
  IN UINT32  Bar
  )
{
  UINT8  *Buffer;
  UINT8  *Image;

  Log (L"9 firmware load self-test\r\n");
  mRpCfg = RpCfg;
  mEpCfg = EpCfg;
  mTestBar = Bar;
  if (!GetImageAndBuffer (&Image, &Buffer)) {
    return;
  }
  if (WifiLinkIsUp () && SmmuWifiPasses ()) {
    ChipOpen (FALSE);
    mResults[StartUpNone] = RunOnce (L"control", 1, StartUpNone, Buffer, Image);
    ChipClose ();
    ChipOpen (TRUE);
    mResults[StartUpReset] = RunOnce (L"reset like the driver", 2, StartUpReset, Buffer, Image);
    mResults[StartUpResetAndLink] = RunOnce (L"and its link registers", 3, StartUpResetAndLink, Buffer, Image);
    ChipSleepAndWake ();
    mResults[RUN_AFTER_SLEEP] = RunOnce (L"after sleeping in D3", 4, StartUpNone, Buffer, Image);
    if (ChipOffAndOn ()) {
      mResults[RUN_AFTER_CYCLE] = RunOnce (L"after switching the chip off and on", 5, StartUpNone, Buffer, Image);
      if (TestHighMemory (Image)) {
        ChipClose ();
      }
    }                                            // else leave it alone: the caller resets the controller and the chip
  }
  FreeImageAndBuffer (Image, Buffer);
  LogFlush ();
}

/** Last ExitBootServices step.  No boot services: no memory, no files, no console. **/
STATIC
VOID
EFIAPI
HandoverTest (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mHandover = TRUE;
  LogSwitchToLate ();
  Log (L"MunchPcie: OS handover test\r\n");
  // Without power or the SMMU entry a download would freeze the phone.
  if (WifiLinkIsUp () && SmmuWifiPasses ()) {
    ChipOpen (TRUE);
    RunOnce (L"during the handover", HANDOVER_SESSION, StartUpNone, mHandoverBuffer, mHandoverImage);
    ChipClose ();
  } else {
    Log (L"  NOT RUN\r\n");
  }
  Log (L"Take a photo now. The OS continues in 10 seconds.\r\n");
  MicroSecondDelay (HANDOVER_HOLD_US);
}

/** ExitBootServices handlers run newest first.  Queue the test behind all of them. **/
STATIC
VOID
EFIAPI
HandoverStarts (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->SignalEvent (mHandoverEvent);
}

VOID
WifiHandoverTestPrepare (
  VOID
  )
{
  EFI_EVENT  Exit;

  if (!GetImageAndBuffer (&mHandoverImage, &mHandoverBuffer)) {
    return;
  }
  if (EFI_ERROR (gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, HandoverTest, NULL, &mHandoverEvent))) {
    FreeImageAndBuffer (mHandoverImage, mHandoverBuffer);
    return;
  }
  if (EFI_ERROR (gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_CALLBACK, HandoverStarts, NULL, &Exit))) {
    gBS->CloseEvent (mHandoverEvent);
    FreeImageAndBuffer (mHandoverImage, mHandoverBuffer);
    return;
  }
  Log (L"handover test is ready: have a camera at hand\r\n");
}

VOID
WifiLoadSelfTestSummary (
  VOID
  )
{
  UINTN  I;

  for (I = 0; I < ARRAY_SIZE (mResults); I++) {
    Log (L"self-test %u: %a, err %08x dbg1 %08x, %u ms\r\n", (UINT32)I + 1, Verdict (&mResults[I]),
         mResults[I].Error, mResults[I].Debug1, mResults[I].Ms);
  }
}
