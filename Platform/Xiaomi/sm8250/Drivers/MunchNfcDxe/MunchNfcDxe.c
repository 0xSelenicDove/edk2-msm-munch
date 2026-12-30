/** @file
  NFC chip-alive test for Xiaomi munch (SM8250): does the NFC controller answer an NCI command?

  Nothing in Windows is involved.  This proves the hardware side before a Windows driver is
  started (see docs/fingerprint-nfc-investigation.md).  From Xiaomi's device tree (nq@28):
    * chip : NXP NFC controller, NCI protocol, I2C address 0x28
    * bus  : QUP wrapper 0, serial engine 1 (0x984000), GPIO 4 SDA, 5 SCL (function qup1)
    * VEN  : GPIO 83 (chip enable, active high)
    * DWL  : GPIO 110 (firmware download mode, kept low = normal mode)
    * IRQ  : GPIO 111 (high = the chip has data to read)

  No rail is switched: the device tree names no regulator for the chip.

  Steps:
    1. enable the QUP clocks; stop if they do not run (touching the engine would hang)
    2. set the serial engine up as a 100 kHz I2C master, polled FIFO (as battery.asl does)
    3. pulse VEN, send NCI CORE_RESET "keep configuration", then CORE_INIT, and log the answers

  Nothing is stored in the chip.  VEN is left low (chip off).

  It runs after the other ReadyToBoot handlers, so after MunchTouchDxe, which uses the same
  QUP wrapper.  Nothing is shown on screen: the log goes to \\munch-nfc.log on the ESP, written
  before each risky step so that a hang leaves the last step behind.
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/SimpleFileSystem.h>

#define NFC_LOG_FILE          L"munch-nfc.log"
#define LOG_CAPACITY          8192

// ---------------------------------------------------------------- clocks (GCC)
#define GCC_QUP_VOTE_REG      0x00152008U
#define GCC_WRAP0_M_AHB_CBCR  0x00117004U
#define GCC_WRAP0_S_AHB_CBCR  0x00117008U
#define GCC_WRAP0_S1_CBCR     0x0011713CU
#define GCC_WRAP0_S1_RCG_CMD  0x00117140U
#define GCC_WRAP0_S1_RCG_CFG  0x00117144U
#define GCC_WRAP0_S1_RCG_DFS  0x00117154U
#define GCC_WRAP0_S1_RCG_LVL0 0x0011715CU    // rate the hardware picks for GENI_CLK_SEL 0

// wrapper 0: bit6 m_ahb, bit7 s_ahb, bit8 core, bit9 core_2x, bit11 serial engine 1
#define QUP_VOTE_BITS         (BIT6 | BIT7 | BIT8 | BIT9 | BIT11)
#define CBCR_CLK_OFF          BIT31
#define CBCR_HW_GATING        BIT1
#define RCG_CMD_UPDATE        BIT0
#define RCG_CMD_ROOT_EN       BIT1
#define RCG_DFS_EN            BIT0

// ---------------------------------------------------------------- pin controller
#define TLMM_NORTH            0x0F900000U    // every NFC pin is on this tile
#define PIN_REG(Gpio)         (TLMM_NORTH + 0x1000U * (Gpio))

#define PIN_SDA               PIN_REG (4U)
#define PIN_SCL               PIN_REG (5U)
#define PIN_CLKREQ            PIN_REG (7U)
#define PIN_VEN               PIN_REG (83U)
#define PIN_DWL               PIN_REG (110U)
#define PIN_IRQ               PIN_REG (111U)

// ctl register: pull [1:0] (0 none, 1 down, 3 up), function [5:2], drive [8:6] (0 = 2 mA), oe bit 9.
#define PIN_CTL_QUP1          (1U << 2)
#define PIN_CTL_INPUT_DOWN    1U
#define PIN_CTL_OUTPUT        BIT9
#define PIN_IO                4U             // bit0 input value, bit1 output value
#define PIN_IO_IN             BIT0
#define PIN_IO_OUT            BIT1

// ---------------------------------------------------------------- GENI serial engine 1
#define SE1_BASE              0x00984000U

#define GENI_FORCE_DEFAULT    0x020U
#define GENI_OUTPUT_CTRL      0x024U
#define GENI_CGC_CTRL         0x028U
#define GENI_STATUS           0x040U
#define GENI_SER_M_CLK_CFG    0x048U
#define GENI_IF_DISABLE_RO    0x064U
#define GENI_FW_REVISION_RO   0x068U
#define GENI_CLK_SEL          0x07CU
#define GENI_BYTE_GRAN        0x254U
#define GENI_DMA_MODE_EN      0x258U
#define GENI_TX_PACKING_CFG0  0x260U
#define GENI_TX_PACKING_CFG1  0x264U
#define I2C_TX_TRANS_LEN      0x26CU
#define I2C_RX_TRANS_LEN      0x270U
#define I2C_SCL_COUNTERS      0x278U
#define GENI_RX_PACKING_CFG0  0x284U
#define GENI_RX_PACKING_CFG1  0x288U
#define GENI_M_CMD0           0x600U
#define GENI_M_CMD_CTRL       0x604U
#define GENI_M_IRQ_STATUS     0x610U
#define GENI_M_IRQ_EN         0x614U
#define GENI_M_IRQ_CLEAR      0x618U
#define GENI_TX_FIFO          0x700U
#define GENI_RX_FIFO          0x780U
#define GENI_RX_FIFO_STATUS   0x804U
#define GENI_SE_GSI_EVENT_EN  0xE18U
#define GENI_SE_IRQ_EN        0xE1CU
#define DMA_GENERAL_CFG       0xE30U

#define GENI_STATUS_M_ACTIVE  BIT0
#define GENI_PROTOCOL_I2C     3U
#define RX_FIFO_WORDS_MASK    0x01FFFFFFU
#define M_CMD_ABORT           BIT1
#define I2C_CMD_WRITE         (1U << 27)
#define I2C_CMD_READ          (2U << 27)
#define I2C_ADDR_SHIFT        9

#define M_IRQ_DONE            BIT0
#define M_IRQ_NACK            BIT10
// overrun, illegal command, command failure, no answer, bus error, arbitration lost
#define M_IRQ_ERRORS          (BIT1 | BIT2 | BIT3 | M_IRQ_NACK | BIT12 | BIT13)

#define I2C_TIMEOUT_US        100000U
#define I2C_POLL_US           10U

#define SE_READ(Off)          MmioRead32 (SE1_BASE + (Off))
#define SE_WRITE(Off, Val)    MmioWrite32 (SE1_BASE + (Off), (Val))

// ---------------------------------------------------------------- NCI
#define NFC_I2C_ADDR          0x28U
#define NFC_VEN_DELAY_US      10000U
#define NFC_ATTEMPTS          4U
#define NFC_FORCED_CLOCK_FROM 3U             // attempts from here on force the clock on
#define NCI_HEADER_LEN        3U
#define NCI_MAX_PACKET        (NCI_HEADER_LEN + 255U)
#define NCI_ANSWER_MS         200U
#define NCI_MAX_EXTRA         4U             // unasked notifications to skip
#define NCI_RESET_NTF_MS      100U
#define NCI_MT_RESPONSE       0x40U          // byte 0 of a CORE response
#define NCI_MT_NOTIFICATION   0x60U          // byte 0 of a CORE notification
#define NCI_OID_RESET         0x00U
#define NCI_OID_INIT          0x01U
#define NCI_1_RESET_RSP_LEN   3U             // NCI 1.0: status, version, configuration
#define NXP_TRAILER_LEN       4U             // NXP info: chip, ROM, firmware major, minor

STATIC CHAR8    mLog[LOG_CAPACITY];
STATIC UINTN    mLogLen;
STATIC BOOLEAN  mLogFileStarted;

// ---------------------------------------------------------------------------- logging

/** Write the whole log to the first volume with an \\EFI directory (the ESP).  Best effort. **/
STATIC
VOID
LogFlush (
  VOID
  )
{
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            I;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  UINTN                            Size;
  BOOLEAN                          Done;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    return;
  }

  Done = FALSE;
  for (I = 0; (I < Count) && !Done; I++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }
    if (!EFI_ERROR (Root->Open (Root, &File, L"EFI", EFI_FILE_MODE_READ, 0))) {
      File->Close (File);
      // First flush of this boot: drop the previous run's file so no stale tail remains.
      if (!mLogFileStarted &&
          !EFI_ERROR (Root->Open (Root, &File, NFC_LOG_FILE, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) {
        File->Delete (File);
      }
      mLogFileStarted = TRUE;
      if (!EFI_ERROR (Root->Open (Root, &File, NFC_LOG_FILE,
                                  EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0))) {
        Size = mLogLen;
        File->Write (File, &Size, mLog);
        File->Close (File);
        Done = TRUE;
      }
    }
    Root->Close (Root);
  }
  gBS->FreePool (Handles);
}

STATIC
VOID
NfcLog (
  IN CONST CHAR8  *Format,
  ...
  )
{
  VA_LIST  Args;

  VA_START (Args, Format);
  mLogLen += AsciiVSPrint (&mLog[mLogLen], LOG_CAPACITY - mLogLen, Format, Args);
  VA_END (Args);
}

STATIC
VOID
NfcLogHex (
  IN CONST CHAR8  *Label,
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINTN  I;

  NfcLog ("  %a (%u):", Label, (UINT32)Len);
  for (I = 0; I < Len; I++) {
    NfcLog (" %02x", Data[I]);
  }
  NfcLog ("\r\n");
}

// ---------------------------------------------------------------------------- GPIO

STATIC
VOID
PinOutput (
  IN UINT32   Pin,
  IN BOOLEAN  High
  )
{
  MmioWrite32 (Pin + PIN_IO, High ? PIN_IO_OUT : 0);
}

STATIC
UINT32
PinInput (
  IN UINT32  Pin
  )
{
  return MmioRead32 (Pin + PIN_IO) & PIN_IO_IN;
}

// ---------------------------------------------------------------------------- clocks

/** Turn on wrapper 0 and serial engine 1.  FALSE if a clock does not run. **/
STATIC
BOOLEAN
EnableClocks (
  VOID
  )
{
  UINT32  M;
  UINT32  S;
  UINT32  C;
  UINT32  Retry;

  M = S = C = 0;
  MmioOr32 (GCC_QUP_VOTE_REG, QUP_VOTE_BITS);
  // With hardware gating the status bit reads "off" whenever the branch is idle.
  MmioAnd32 (GCC_WRAP0_S_AHB_CBCR, ~(UINT32)CBCR_HW_GATING);

  for (Retry = 0; Retry < 2000; Retry++) {                    // 20 ms
    M = MmioRead32 (GCC_WRAP0_M_AHB_CBCR);
    S = MmioRead32 (GCC_WRAP0_S_AHB_CBCR);
    C = MmioRead32 (GCC_WRAP0_S1_CBCR);
    if (((M | S | C) & CBCR_CLK_OFF) == 0) {
      NfcLog ("  clocks on (m %08x s %08x se1 %08x)\r\n", M, S, C);
      return TRUE;
    }
    MicroSecondDelay (10);
  }
  NfcLog ("  clocks did NOT start (m %08x s %08x se1 %08x): stopping\r\n", M, S, C);
  return FALSE;
}

/**
  Set the clock source of serial engine 1 to the 19.2 MHz crystal.

  Force FALSE: leave hardware rate switching (DFS) as the bootloader set it, like the battery
  code in battery.asl.  If DFS is on, the rate then comes from "level0" instead.
  Force TRUE: switch DFS off and keep the clock source on, like MunchBtDxe.
  The first run switched DFS off without ROOT_EN, and the engine's first command never finished.
  A missing clock is the suspected cause, not a proven one.
**/
STATIC
BOOLEAN
SetEngineClock (
  IN BOOLEAN  Force
  )
{
  UINT32  Retry;

  NfcLog ("  se1 clock source (%a): cmd %08x cfg %08x dfs %08x level0 %08x\r\n",
          Force ? "force on" : "leave dfs", MmioRead32 (GCC_WRAP0_S1_RCG_CMD), MmioRead32 (GCC_WRAP0_S1_RCG_CFG),
          MmioRead32 (GCC_WRAP0_S1_RCG_DFS), MmioRead32 (GCC_WRAP0_S1_RCG_LVL0));

  if (Force) {
    MmioAnd32 (GCC_WRAP0_S1_RCG_DFS, ~(UINT32)RCG_DFS_EN);
  }
  MmioWrite32 (GCC_WRAP0_S1_RCG_CFG, 0);
  if (Force) {
    MmioOr32 (GCC_WRAP0_S1_RCG_CMD, RCG_CMD_ROOT_EN);
  }
  MmioOr32 (GCC_WRAP0_S1_RCG_CMD, RCG_CMD_UPDATE);

  for (Retry = 0; Retry < 1000; Retry++) {
    if ((MmioRead32 (GCC_WRAP0_S1_RCG_CMD) & RCG_CMD_UPDATE) == 0) {
      NfcLog ("  se1 clock source now: cmd %08x cfg %08x dfs %08x branch %08x\r\n",
              MmioRead32 (GCC_WRAP0_S1_RCG_CMD), MmioRead32 (GCC_WRAP0_S1_RCG_CFG),
              MmioRead32 (GCC_WRAP0_S1_RCG_DFS), MmioRead32 (GCC_WRAP0_S1_CBCR));
      return TRUE;
    }
    MicroSecondDelay (10);
  }
  NfcLog ("  se1 clock source did not update\r\n");
  return FALSE;
}

// ---------------------------------------------------------------------------- I2C

/** Set serial engine 1 up as an I2C master, 100 kHz, polled FIFO. **/
STATIC
BOOLEAN
I2cInit (
  VOID
  )
{
  UINT32  Firmware;
  UINT32  IfDisable;

  Firmware  = SE_READ (GENI_FW_REVISION_RO);
  IfDisable = SE_READ (GENI_IF_DISABLE_RO);
  NfcLog ("  se1: firmware %08x (protocol %u, need %u) ifdis %08x status %08x\r\n",
          Firmware, (Firmware >> 8) & 0xFF, GENI_PROTOCOL_I2C, IfDisable, SE_READ (GENI_STATUS));

  if (((Firmware >> 8) & 0xFF) != GENI_PROTOCOL_I2C) {
    NfcLog ("  se1 has no I2C firmware: stopping\r\n");
    return FALSE;
  }
  if ((IfDisable & BIT0) != 0) {
    NfcLog ("  se1 FIFO is disabled (DMA only): stopping\r\n");
    return FALSE;
  }

  MmioWrite32 (PIN_SDA, PIN_CTL_QUP1);
  MmioWrite32 (PIN_SCL, PIN_CTL_QUP1);

  SE_WRITE (GENI_SE_GSI_EVENT_EN, 0);
  SE_WRITE (GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
  SE_WRITE (GENI_CGC_CTRL, SE_READ (GENI_CGC_CTRL) | 0x7FU);
  SE_WRITE (DMA_GENERAL_CFG, SE_READ (DMA_GENERAL_CFG) | 0xFU);
  SE_WRITE (GENI_OUTPUT_CTRL, 0x7FU);
  SE_WRITE (GENI_FORCE_DEFAULT, BIT0);
  SE_WRITE (GENI_SE_IRQ_EN, SE_READ (GENI_SE_IRQ_EN) | 0xFU);
  SE_WRITE (GENI_M_IRQ_EN, SE_READ (GENI_M_IRQ_EN) | 0x7FU);
  SE_WRITE (GENI_DMA_MODE_EN, SE_READ (GENI_DMA_MODE_EN) & ~(UINT32)BIT0);

  // Four bytes per FIFO word, first byte lowest, most significant bit first.
  SE_WRITE (GENI_TX_PACKING_CFG0, 0x0007F8FEU);
  SE_WRITE (GENI_TX_PACKING_CFG1, 0x000FFEFEU);
  SE_WRITE (GENI_RX_PACKING_CFG0, 0x0007F8FEU);
  SE_WRITE (GENI_RX_PACKING_CFG1, 0x000FFEFEU);
  SE_WRITE (GENI_BYTE_GRAN, 0);

  SE_WRITE (GENI_CLK_SEL, 0);
  SE_WRITE (GENI_SER_M_CLK_CFG, (7U << 4) | BIT0);            // 19.2 MHz / 7
  SE_WRITE (I2C_SCL_COUNTERS, (10U << 20) | (11U << 10) | 26U);

  // A command that got stuck without a clock would block the next one.
  if ((SE_READ (GENI_STATUS) & GENI_STATUS_M_ACTIVE) != 0) {
    SE_WRITE (GENI_M_CMD_CTRL, M_CMD_ABORT);
    MicroSecondDelay (2000);
    NfcLog ("  se1 was busy, aborted: status %08x\r\n", SE_READ (GENI_STATUS));
  }
  return TRUE;
}

/**
  Wait for the running command, taking received bytes out of the FIFO meanwhile.
  Data may be NULL for a write.
**/
STATIC
EFI_STATUS
I2cFinish (
  OUT UINT8  *Data OPTIONAL,
  IN  UINTN  Len
  )
{
  UINT32  Waited;
  UINT32  Irq;
  UINT32  Words;
  UINT32  Word;
  UINTN   Got;
  UINTN   B;

  Got = 0;
  Irq = 0;
  for (Waited = 0; Waited < I2C_TIMEOUT_US; Waited += I2C_POLL_US) {
    // Status first: once it says "done", everything received is already in the FIFO.
    Irq = SE_READ (GENI_M_IRQ_STATUS);
    for (Words = SE_READ (GENI_RX_FIFO_STATUS) & RX_FIFO_WORDS_MASK; Words > 0; Words--) {
      Word = SE_READ (GENI_RX_FIFO);
      for (B = 0; (B < 4) && (Data != NULL) && (Got < Len); B++) {
        Data[Got++] = (UINT8)(Word >> (8 * B));
      }
    }
    if ((Irq & (M_IRQ_ERRORS | M_IRQ_DONE)) != 0) {
      break;
    }
    MicroSecondDelay (I2C_POLL_US);
  }

  if (((Irq & M_IRQ_ERRORS) == 0) && ((Irq & M_IRQ_DONE) != 0)) {
    return ((Data != NULL) && (Got != Len)) ? EFI_BAD_BUFFER_SIZE : EFI_SUCCESS;
  }

  NfcLog ("  i2c failed: irq %08x status %08x sda %u scl %u%a\r\n", Irq, SE_READ (GENI_STATUS),
          PinInput (PIN_SDA), PinInput (PIN_SCL), ((Irq & M_IRQ_NACK) != 0) ? " (no answer)" : "");
  MicroSecondDelay (1000);
  if ((SE_READ (GENI_STATUS) & GENI_STATUS_M_ACTIVE) != 0) {
    SE_WRITE (GENI_M_CMD_CTRL, M_CMD_ABORT);
    MicroSecondDelay (2000);
  }
  return ((Irq & M_IRQ_NACK) != 0) ? EFI_NO_RESPONSE : EFI_DEVICE_ERROR;
}

/** Write up to 8 bytes (they must fit in the FIFO at once). **/
STATIC
EFI_STATUS
I2cWrite (
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINTN   I;
  UINTN   B;
  UINT32  Word;

  SE_WRITE (GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
  SE_WRITE (I2C_TX_TRANS_LEN, (UINT32)Len);
  SE_WRITE (GENI_M_CMD0, I2C_CMD_WRITE | (NFC_I2C_ADDR << I2C_ADDR_SHIFT));
  for (I = 0; I < Len; I += 4) {
    Word = 0;
    for (B = 0; (B < 4) && (I + B < Len); B++) {
      Word |= (UINT32)Data[I + B] << (8 * B);
    }
    SE_WRITE (GENI_TX_FIFO, Word);
  }
  return I2cFinish (NULL, 0);
}

STATIC
EFI_STATUS
I2cRead (
  OUT UINT8  *Data,
  IN  UINTN  Len
  )
{
  SE_WRITE (GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
  SE_WRITE (I2C_RX_TRANS_LEN, (UINT32)Len);
  SE_WRITE (GENI_M_CMD0, I2C_CMD_READ | (NFC_I2C_ADDR << I2C_ADDR_SHIFT));
  return I2cFinish (Data, Len);
}

// ---------------------------------------------------------------------------- NCI

/** Read one NCI packet once the chip raises its interrupt pin.  Returns its length, 0 if none. **/
STATIC
UINTN
NciRead (
  OUT UINT8   *Packet,
  IN  UINT32  TimeoutMs
  )
{
  UINT32  Ms;
  UINTN   Len;

  for (Ms = 0; (PinInput (PIN_IRQ) == 0) && (Ms < TimeoutMs); Ms++) {
    MicroSecondDelay (1000);
  }
  if (PinInput (PIN_IRQ) == 0) {
    NfcLog ("  rx: nothing within %u ms (irq pin low)\r\n", TimeoutMs);
    return 0;
  }

  if (EFI_ERROR (I2cRead (Packet, NCI_HEADER_LEN))) {
    return 0;
  }
  Len = Packet[2];
  if ((Len != 0) && EFI_ERROR (I2cRead (&Packet[NCI_HEADER_LEN], Len))) {
    NfcLogHex ("rx header only", Packet, NCI_HEADER_LEN);
    return 0;
  }
  Len += NCI_HEADER_LEN;
  NfcLogHex ("rx", Packet, Len);
  return Len;
}

/** Read packets until a response arrives, skipping notifications.  Returns its length, 0 if none. **/
STATIC
UINTN
NciReadResponse (
  OUT UINT8  *Packet
  )
{
  UINT32  Extra;
  UINTN   Len;

  for (Extra = 0; Extra <= NCI_MAX_EXTRA; Extra++) {
    Len = NciRead (Packet, NCI_ANSWER_MS);
    if ((Len == 0) || (Packet[0] == NCI_MT_RESPONSE)) {
      return Len;
    }
  }
  return 0;
}

/** NXP puts chip, ROM and firmware version in the last four bytes of its identification. **/
STATIC
VOID
LogChip (
  IN CONST UINT8  *Packet,
  IN UINTN        Len
  )
{
  CONST UINT8  *Info;

  if (Len < NCI_HEADER_LEN + NXP_TRAILER_LEN) {
    return;
  }
  Info = &Packet[Len - NXP_TRAILER_LEN];
  NfcLog ("  if NXP: chip %02x rom %02x firmware %02x.%02x\r\n", Info[0], Info[1], Info[2], Info[3]);
}

/** CORE_RESET, then CORE_INIT.  TRUE if the chip answered the reset with a valid response. **/
STATIC
BOOLEAN
NciHello (
  VOID
  )
{
  STATIC CONST UINT8  Reset[] = { 0x20, NCI_OID_RESET, 0x01, 0x00 };      // 0 = keep configuration
  STATIC CONST UINT8  Init1[] = { 0x20, NCI_OID_INIT, 0x00 };
  STATIC CONST UINT8  Init2[] = { 0x20, NCI_OID_INIT, 0x02, 0x00, 0x00 };
  STATIC UINT8        Packet[NCI_MAX_PACKET];
  UINTN               Len;
  UINT32              Extra;
  BOOLEAN             Nci1;

  // Some NXP chips announce themselves right after power-up: take that out of the way first.
  for (Extra = 0; (Extra < NCI_MAX_EXTRA) && (PinInput (PIN_IRQ) != 0); Extra++) {
    NfcLog ("  data before the reset:\r\n");
    NciRead (Packet, 0);
  }

  NfcLogHex ("tx", Reset, sizeof (Reset));
  if (EFI_ERROR (I2cWrite (Reset, sizeof (Reset)))) {
    return FALSE;
  }
  Len = NciReadResponse (Packet);
  if ((Len <= NCI_HEADER_LEN) || (Packet[0] != NCI_MT_RESPONSE) || (Packet[1] != NCI_OID_RESET)) {
    return FALSE;
  }
  Nci1 = (Packet[2] == NCI_1_RESET_RSP_LEN);
  NfcLog ("  reset answered, status %02x, NCI %a\r\n", Packet[3], Nci1 ? "1.x" : "2.x");

  if (!Nci1) {
    // NCI 2.x identifies the chip in a notification after the response.
    Len = NciRead (Packet, NCI_RESET_NTF_MS);
    if ((Len != 0) && (Packet[0] == NCI_MT_NOTIFICATION) && (Packet[1] == NCI_OID_RESET)) {
      LogChip (Packet, Len);
    }
  }

  NfcLogHex ("tx", Nci1 ? Init1 : Init2, Nci1 ? sizeof (Init1) : sizeof (Init2));
  if (!EFI_ERROR (I2cWrite (Nci1 ? Init1 : Init2, Nci1 ? sizeof (Init1) : sizeof (Init2)))) {
    Len = NciReadResponse (Packet);
    if ((Len > NCI_HEADER_LEN) && (Packet[0] == NCI_MT_RESPONSE) && (Packet[1] == NCI_OID_INIT)) {
      NfcLog ("  init answered, status %02x\r\n", Packet[3]);
      if (Nci1) {
        LogChip (Packet, Len);
      }
    }
  }
  return TRUE;
}

// ---------------------------------------------------------------------------- main

STATIC
VOID
ChipAliveTest (
  VOID
  )
{
  UINT32   Attempt;
  BOOLEAN  Alive;

  NfcLog ("MunchNfc: NFC chip-alive test\r\n");
  LogFlush ();
  NfcLog ("  pins at entry: ven %08x/%x dwl %08x/%x irq %08x/%x clkreq %08x/%x\r\n",
          MmioRead32 (PIN_VEN), MmioRead32 (PIN_VEN + PIN_IO), MmioRead32 (PIN_DWL), MmioRead32 (PIN_DWL + PIN_IO),
          MmioRead32 (PIN_IRQ), MmioRead32 (PIN_IRQ + PIN_IO), MmioRead32 (PIN_CLKREQ), MmioRead32 (PIN_CLKREQ + PIN_IO));
  LogFlush ();

  if (!EnableClocks ()) {
    return;
  }
  // If this fails, the later attempts still force the clock on.
  SetEngineClock (FALSE);
  NfcLog ("  next: first access to serial engine 1\r\n");
  LogFlush ();
  if (!I2cInit ()) {
    return;
  }
  LogFlush ();

  // Value first, then direction, so the pins never glitch high.  The interrupt pin is pulled
  // down (Linux pulls it up), so a missing chip reads as "no data".
  PinOutput (PIN_VEN, FALSE);
  MmioWrite32 (PIN_VEN, PIN_CTL_OUTPUT);
  PinOutput (PIN_DWL, FALSE);
  MmioWrite32 (PIN_DWL, PIN_CTL_OUTPUT);
  MmioWrite32 (PIN_IRQ, PIN_CTL_INPUT_DOWN);

  Alive = FALSE;
  for (Attempt = 1; (Attempt <= NFC_ATTEMPTS) && !Alive; Attempt++) {
    if (Attempt == NFC_FORCED_CLOCK_FROM) {
      LogFlush ();
      if (!SetEngineClock (TRUE) || !I2cInit ()) {
        break;
      }
    }
    PinOutput (PIN_VEN, FALSE);
    MicroSecondDelay (NFC_VEN_DELAY_US);
    PinOutput (PIN_VEN, TRUE);
    MicroSecondDelay (NFC_VEN_DELAY_US);
    NfcLog ("attempt %u: ven high, irq %u sda %u scl %u\r\n", Attempt,
            PinInput (PIN_IRQ), PinInput (PIN_SDA), PinInput (PIN_SCL));
    LogFlush ();
    Alive = NciHello ();
  }

  NfcLog ("MunchNfc: RESULT %a\r\n", Alive ? "chip ALIVE (it answers NCI)" : "no valid answer from the chip");

  // Chip off, engine quiet: nothing in Windows uses either yet.
  PinOutput (PIN_VEN, FALSE);
  SE_WRITE (GENI_M_IRQ_EN, 0);
  SE_WRITE (GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
}

STATIC
VOID
EFIAPI
MunchNfcRun (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  ChipAliveTest ();
  LogFlush ();
}

/**
  ReadyToBoot handlers run in no promised order.  Queue the test as a new event instead of running
  it here: it is dispatched after the handlers already queued, MunchTouchDxe's among them.
**/
STATIC
VOID
EFIAPI
MunchNfcReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_EVENT  Run;

  gBS->CloseEvent (Event);
  if (!EFI_ERROR (gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, MunchNfcRun, NULL, &Run))) {
    gBS->SignalEvent (Run);
  }
}

EFI_STATUS
EFIAPI
MunchNfcDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_EVENT  Event;

  return gBS->CreateEventEx (
                EVT_NOTIFY_SIGNAL,
                TPL_CALLBACK,
                MunchNfcReadyToBoot,
                NULL,
                &gEfiEventReadyToBootGuid,
                &Event
                );
}
