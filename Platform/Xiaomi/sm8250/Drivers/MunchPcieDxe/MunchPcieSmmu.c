/** @file
  Memory access (DMA) for PCIe root complex 0 on SM8250.

  Every PCIe memory access carries a stream ID that the apps SMMU checks.  Android maps the root port
  (00:00.0) to stream 0x1C00 and the Wi-Fi chip (01:00.0) to 0x1C01 (iommu-map in the phone's device
  tree).  Without that the QCA6390 cannot fetch its firmware from RAM: the Windows driver logs
  "MHIDownloadSBL: ERROR - image transfer failed".

  We ship no IORT table, so Windows does not manage this SMMU and keeps what is set here.  The two
  streams get a bypass entry: the chip can then reach all memory, which is acceptable for bring-up only.

  Sequences: mainline Linux qcom_pcie_config_sid_1_9_0 (pcie-qcom.c) and qcom_smmu_cfg_probe
  (arm-smmu-qcom.c, including the workaround for hypervisors that turn "bypass" into "fault").
**/

#include <Library/IoLib.h>

#include "MunchPcieSmmu.h"

// ---------------------------------------------------------------- BDF -> stream ID table (PARF)
#define PARF_BDF_TO_SID_TABLE   0x01C02000U      // 256 words, indexed by CRC-8 (poly 7) of the BDF
#define PARF_BDF_TO_SID_CFG     0x01C02C00U
#define BDF_TO_SID_BYPASS       BIT0
#define BDF_TO_SID_ENTRIES      256U

#define SID_BASE                0x1C00U          // qcom,smmu-sid-base
#define SID_ROOT_PORT           0x1C00U
#define SID_WIFI                0x1C01U
#define SID_RC0_MASK            0x007FU          // RC0 owns 0x1C00-0x1C7F, RC1 starts at 0x1C80

#define BDF_WIFI                0x0100U          // 01:00.0
#define BDF_WIFI_HASH           0x15U            // CRC-8 of the bytes 01 00
// Entry layout: BDF [31:16], SID - base [15:8], next index [7:0].  The root port (BDF 0, offset 0)
// hashes to index 0 and its entry is 0, i.e. the cleared table already describes it.
#define BDF_WIFI_ENTRY          ((BDF_WIFI << 16) | ((SID_WIFI - SID_BASE) << 8))

// ---------------------------------------------------------------- apps SMMU (MMU-500)
#define SMMU_BASE               0x15000000U
#define SMMU_CR0                0x000U
#define CR0_CLIENTPD            BIT0
#define CR0_EXIDENABLE          BIT3
#define SMMU_ID0                0x020U
#define ID0_SMS                 BIT27
#define ID0_NUMSMRG             0xFFU
#define SMMU_ID1                0x024U
#define ID1_NUMCB               0xFFU
#define SMMU_GFAR               0x040U
#define SMMU_GFSR               0x048U
#define SMMU_GFSYNR0            0x050U
#define SMMU_GFSYNR1            0x054U
#define SMMU_SMR(N)             (0x800U + (N) * 4U)
#define SMR_VALID               BIT31
#define SMMU_S2CR(N)            (0xC00U + (N) * 4U)
#define S2CR_TYPE(V)            (((V) >> 16) & 3U)
#define S2CR_CBNDX(V)           ((V) & 0xFFU)
#define S2CR_TYPE_TRANS         0U
#define S2CR_TYPE_BYPASS        1U
#define S2CR_BYPASS             ((S2CR_TYPE_BYPASS << 16) | 0xFFU)
#define CBAR_S1_TRANS_S2_BYPASS BIT16
#define SCTLR_M                 BIT0
#define CBA2R_BANK0             0x800U           // in the same page as CBAR
#define CBA2R_VA64              BIT0             // the bank takes 64-bit addresses instead of 32-bit ones
#define CB_TCR2                 0x010U
#define TCR2_40_BIT             0x2U             // PASIZE
#define TCR2_NO_SIGN_EXTENSION  0x00038000U      // SEP = 7; 0 would treat bit 31 as the sign of an address
#define CB_FSR                  0x058U           // context bank: fault status, address, syndrome
#define CB_FAR                  0x060U
#define CB_FSYNR0               0x068U
// Untranslated accesses are made write-back cacheable (RACFG = RA, WACFG = WA, MTCFG, MemAttr = 0xF), as
// Qualcomm's Android driver does for dma-coherent devices.  RC0 is one, and our ACPI says _CCA = 1, so
// Windows leaves data in the CPU caches.  With 0 here the chip may read stale RAM.
//
// HUPCF: keep serving the chip while an earlier fault is still recorded.  Windows never clears faults, and one is
// recorded in every boot.  Without this bit the chip then got no usable data and refused its firmware (code 10).
#define SCTLR_HUPCF             BIT8
#define SCTLR_COHERENT_BYPASS   (0x0A1F0000U | SCTLR_HUPCF)

#define NO_INDEX                0xFFFFFFFFU

#define SMMU_R(Off)             MmioRead32 (SMMU_BASE + (Off))
#define SMMU_W(Off, V)          MmioWrite32 (SMMU_BASE + (Off), (V))

STATIC UINT32  mGroups;                          // number of stream matching groups
STATIC UINT32  mBypassBank = NO_INDEX;           // context bank that emulates bypass, if needed
STATIC UINT32  mBypassBankOffset;                // its register page
STATIC UINT32  mBypassBankAttributes;            // its CBA2R

STATIC
VOID
SidTableSetup (
  VOID
  )
{
  UINT32  I;

  Log (L"  bdf2sid cfg before %08x\r\n", MmioRead32 (PARF_BDF_TO_SID_CFG));
  MmioWrite32 (PARF_BDF_TO_SID_CFG, MmioRead32 (PARF_BDF_TO_SID_CFG) & ~(UINT32)BDF_TO_SID_BYPASS);
  for (I = 0; I < BDF_TO_SID_ENTRIES; I++) {
    MmioWrite32 (PARF_BDF_TO_SID_TABLE + I * 4, 0);
  }
  MmioWrite32 (PARF_BDF_TO_SID_TABLE + BDF_WIFI_HASH * 4, BDF_WIFI_ENTRY);
  Log (L"  bdf2sid cfg %08x wifi entry %08x\r\n", MmioRead32 (PARF_BDF_TO_SID_CFG),
       MmioRead32 (PARF_BDF_TO_SID_TABLE + BDF_WIFI_HASH * 4));
}

STATIC
BOOLEAN
SmrMatches (
  IN UINT32  Smr,
  IN UINT32  Sid
  )
{
  UINT32  Mask;

  Mask = (Smr >> 16) & 0x7FFFU;
  return ((Smr & SMR_VALID) != 0) && (((Smr ^ Sid) & 0x7FFFU & ~Mask) == 0);
}

/** TRUE when an entry covers streams of RC0 only, so changing it cannot affect another device. **/
STATIC
BOOLEAN
SmrIsRc0Only (
  IN UINT32  Smr
  )
{
  return ((Smr & 0xFFFFU & ~SID_RC0_MASK) == SID_BASE) && (((Smr >> 16) & 0x7FFFU & ~SID_RC0_MASK) == 0);
}

STATIC
VOID
DumpEntries (
  VOID
  )
{
  UINT32  I;
  UINT32  Used;

  Used = 0;
  for (I = 0; I < mGroups; I++) {
    if ((SMMU_R (SMMU_SMR (I)) & SMR_VALID) != 0) {
      LogQuiet (L"  smr[%u] %08x s2cr %08x\r\n", I, SMMU_R (SMMU_SMR (I)), SMMU_R (SMMU_S2CR (I)));
      Used++;
    }
  }
  Log (L"  smmu entries in use: %u of %u\r\n", Used, mGroups);
}

/**
  Most of the phone's memory is above 4 GB, and Windows may put the chip's buffers there.  A bank for 32-bit addresses
  is suspected to refuse those.  Off is only for the self-test.
**/
VOID
SmmuWideAddresses (
  IN BOOLEAN  On
  )
{
  if (mBypassBank == NO_INDEX) {
    return;
  }
  SMMU_W (mBypassBankAttributes, On ? CBA2R_VA64 : 0);
  SMMU_W (mBypassBankOffset + CB_TCR2, On ? (TCR2_40_BIT | TCR2_NO_SIGN_EXTENSION) : 0);
  Log (L"    64-bit addresses %a: cba2r %08x tcr2 %08x\r\n", On ? "on" : "off", SMMU_R (mBypassBankAttributes),
       SMMU_R (mBypassBankOffset + CB_TCR2));
}

/** Context bank with translation switched off (addresses pass through unchanged), for S2CR "bypass" emulation. **/
STATIC
BOOLEAN
BypassBankSetup (
  VOID
  )
{
  UINT32  Id1;
  UINT32  Shift;
  UINT32  Pages;
  UINT32  Bank;
  UINT32  Sctlr;
  UINT32  I;

  if (mBypassBank != NO_INDEX) {
    return TRUE;
  }
  Id1 = SMMU_R (SMMU_ID1);
  if ((Id1 & ID1_NUMCB) == 0) {
    return FALSE;
  }
  Shift = ((Id1 & BIT31) != 0) ? 16 : 12;
  Pages = 1U << (((Id1 >> 28) & 7U) + 1);
  Bank  = (Id1 & ID1_NUMCB) - 1;                 // Linux reserves the last bank for this, too
  for (I = 0; I < mGroups; I++) {
    if (((SMMU_R (SMMU_SMR (I)) & SMR_VALID) != 0) && (S2CR_TYPE (SMMU_R (SMMU_S2CR (I))) == S2CR_TYPE_TRANS) &&
        (S2CR_CBNDX (SMMU_R (SMMU_S2CR (I))) == Bank)) {
      Log (L"  context bank %u is in use: stop\r\n", Bank);
      return FALSE;
    }
  }

  Sctlr = (Pages + Bank) << Shift;               // SCTLR is the first register of the bank's page
  Log (L"  context bank %u at +%x ...\r\n", Bank, Sctlr);
  LogFlush ();
  SMMU_W (Sctlr, SCTLR_COHERENT_BYPASS);
  SMMU_W ((1U << Shift) + Bank * 4, CBAR_S1_TRANS_S2_BYPASS);
  Log (L"    sctlr %08x cbar %08x\r\n", SMMU_R (Sctlr), SMMU_R ((1U << Shift) + Bank * 4));
  if ((SMMU_R (Sctlr) & SCTLR_M) != 0) {
    return FALSE;
  }
  mBypassBank           = Bank;
  mBypassBankOffset     = Sctlr;
  mBypassBankAttributes = (1U << Shift) + CBA2R_BANK0 + Bank * 4;
  SmmuWideAddresses (TRUE);
  return TRUE;
}

/** Point entry Index at "no translation"; returns FALSE if the hardware refuses both ways of doing it. **/
STATIC
BOOLEAN
SetPassThrough (
  IN UINT32  Index
  )
{
  SMMU_W (SMMU_S2CR (Index), S2CR_BYPASS);
  if (S2CR_TYPE (SMMU_R (SMMU_S2CR (Index))) == S2CR_TYPE_BYPASS) {
    return TRUE;
  }
  Log (L"  bypass refused (s2cr %08x): using a context bank\r\n", SMMU_R (SMMU_S2CR (Index)));
  if (!BypassBankSetup ()) {
    return FALSE;
  }
  SMMU_W (SMMU_S2CR (Index), (S2CR_TYPE_TRANS << 16) | mBypassBank);
  return (S2CR_TYPE (SMMU_R (SMMU_S2CR (Index))) == S2CR_TYPE_TRANS) &&
         (S2CR_CBNDX (SMMU_R (SMMU_S2CR (Index))) == mBypassBank);
}

STATIC
VOID
AllowStream (
  IN UINT32  Sid
  )
{
  UINT32   I;
  UINT32   Smr;
  UINT32   Match;
  UINT32   Free;
  BOOLEAN  Ok;

  Match = NO_INDEX;
  Free  = NO_INDEX;
  for (I = 0; I < mGroups; I++) {
    Smr = SMMU_R (SMMU_SMR (I));
    if ((Smr & SMR_VALID) == 0) {
      Free = I;                                  // ends up as the highest free entry
    } else if (SmrMatches (Smr, Sid)) {
      if (Match != NO_INDEX) {
        Log (L"  sid %04x: entries %u and %u both match, left alone\r\n", Sid, Match, I);
        return;
      }
      Match = I;
    }
  }

  if (Match != NO_INDEX) {
    Smr = SMMU_R (SMMU_SMR (Match));
    Log (L"  sid %04x: existing entry %u smr %08x s2cr %08x\r\n", Sid, Match, Smr, SMMU_R (SMMU_S2CR (Match)));
    if (!SmrIsRc0Only (Smr)) {
      Log (L"  sid %04x: entry is shared with other devices, left alone\r\n", Sid);
      return;
    }
    Ok = SetPassThrough (Match);
    I  = Match;
  } else if (Free != NO_INDEX) {
    // Route first, then make the entry valid, so the stream never sees a half-written entry.
    Ok = SetPassThrough (Free);
    if (Ok) {
      SMMU_W (SMMU_SMR (Free), SMR_VALID | Sid);
      Ok = SmrMatches (SMMU_R (SMMU_SMR (Free)), Sid);
    }
    I = Free;
  } else {
    Log (L"  sid %04x: no free entry\r\n", Sid);
    return;
  }
  Log (L"  sid %04x: entry %u smr %08x s2cr %08x %a\r\n", Sid, I, SMMU_R (SMMU_SMR (I)), SMMU_R (SMMU_S2CR (I)),
       Ok ? "OK" : "FAILED");
}

BOOLEAN
SmmuWifiPasses (
  VOID
  )
{
  UINT32   I;
  UINT32   S2cr;
  UINT32   Sctlr;
  BOOLEAN  Ok;

  for (I = 0; I < mGroups; I++) {
    if (SmrMatches (SMMU_R (SMMU_SMR (I)), SID_WIFI)) {
      S2cr  = SMMU_R (SMMU_S2CR (I));
      Sctlr = (mBypassBank != NO_INDEX) ? SMMU_R (mBypassBankOffset) : 0;
      Ok    = (S2CR_TYPE (S2cr) == S2CR_TYPE_BYPASS) ||
              ((S2CR_TYPE (S2cr) == S2CR_TYPE_TRANS) && (S2CR_CBNDX (S2cr) == mBypassBank) && ((Sctlr & SCTLR_M) == 0));
      Log (L"  smmu cr0 %08x entry %u s2cr %08x sctlr %08x %a\r\n", SMMU_R (SMMU_CR0), I, S2cr, Sctlr,
           Ok ? "ok" : "CHANGED");
      return Ok;
    }
  }
  Log (L"  smmu: no entry for the chip\r\n");
  return FALSE;
}

VOID
SmmuFaultsClear (
  VOID
  )
{
  SMMU_W (SMMU_GFSR, SMMU_R (SMMU_GFSR));        // write 1 to clear
  if (mBypassBank != NO_INDEX) {
    SMMU_W (mBypassBankOffset + CB_FSR, SMMU_R (mBypassBankOffset + CB_FSR));
  }
}

VOID
SmmuFaultsLog (
  VOID
  )
{
  Log (L"    smmu gfsr %08x far %08x synr %08x %08x", SMMU_R (SMMU_GFSR), SMMU_R (SMMU_GFAR),
       SMMU_R (SMMU_GFSYNR0), SMMU_R (SMMU_GFSYNR1));
  if (mBypassBank != NO_INDEX) {
    Log (L" bank fsr %08x far %08x%08x synr %08x", SMMU_R (mBypassBankOffset + CB_FSR),
         SMMU_R (mBypassBankOffset + CB_FAR + 4), SMMU_R (mBypassBankOffset + CB_FAR), SMMU_R (mBypassBankOffset + CB_FSYNR0));
  }
  Log (L"\r\n");
}

VOID
SmmuAllowPcie0 (
  VOID
  )
{
  UINT32  Cr0;
  UINT32  Id0;

  SidTableSetup ();
  LogFlush ();

  Cr0 = SMMU_R (SMMU_CR0);
  Id0 = SMMU_R (SMMU_ID0);
  Log (L"  smmu cr0 %08x id0 %08x id1 %08x\r\n", Cr0, Id0, SMMU_R (SMMU_ID1));
  Log (L"  smmu gfsr %08x synr0 %08x synr1 %08x\r\n", SMMU_R (SMMU_GFSR), SMMU_R (SMMU_GFSYNR0), SMMU_R (SMMU_GFSYNR1));
  LogFlush ();
  mGroups = Id0 & ID0_NUMSMRG;
  if (((Id0 & ID0_SMS) == 0) || (mGroups == 0) || ((Cr0 & CR0_EXIDENABLE) != 0)) {
    Log (L"  smmu: unexpected layout, entries not touched\r\n");
    return;
  }
  if ((Cr0 & CR0_CLIENTPD) != 0) {
    Log (L"  smmu: switched off, every stream already passes\r\n");
  }

  DumpEntries ();
  LogFlush ();
  AllowStream (SID_ROOT_PORT);
  LogFlush ();
  AllowStream (SID_WIFI);
  LogFlush ();
}
