/** @file
  PSCI conduit test for Xiaomi munch.  Experiment: not for a release.

  Windows ends shutdown and hibernation with PSCI MEM_PROTECT(0).  The secure firmware lists
  that function as supported but refuses the call, and Windows stops with 0xA0.  Windows can
  make PSCI calls with SMC (used now) or HVC (FADT ARM boot flag bit 1).  This test asks
  whether PSCI works over HVC here and what it says about MEM_PROTECT.

  Only queries are made, plus MEM_PROTECT(0), the call Windows itself makes at shutdown.  No
  core is started or stopped and no power state is changed.

  The log is written to \EFI\munch-psci.txt before every step that could hang.
**/

#include <Uefi.h>

#include <Protocol/Cpu.h>
#include <Protocol/DebugSupport.h>
#include <Protocol/SimpleFileSystem.h>

#include <Library/ArmHvcLib.h>
#include <Library/ArmLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define PSCI_LOG_FILE         L"\\EFI\\munch-psci.txt"
#define LOG_CAPACITY          4096U

#define PSCI_VERSION          0x84000000U
#define PSCI_CPU_OFF          0x84000002U
#define PSCI_SYSTEM_OFF       0x84000008U
#define PSCI_SYSTEM_RESET     0x84000009U
#define PSCI_FEATURES         0x8400000AU
#define PSCI_MEM_PROTECT      0x84000013U
#define PSCI_CPU_SUSPEND_64   0xC4000001U
#define PSCI_CPU_ON_64        0xC4000003U
#define PSCI_AFFINITY_INFO_64 0xC4000004U

#define PSCI_VERSION_1_0      0x00010000
#define PSCI_AFFINITY_ON      0
#define MPIDR_AFFINITY_MASK   0xFF00FFFFFFULL

#define HVC_0_INSTRUCTION     0xD4000002U
#define INSTRUCTION_SIZE      4U
#define EXCEPTION_LEVEL_1     1U

typedef enum {
  ConduitSmc,
  ConduitHvc
} PSCI_CONDUIT;

typedef struct {
  UINT32         Function;
  CONST CHAR8    *Name;
} PSCI_FUNCTION;

// Everything Windows needs from PSCI to start cores, idle, restart and turn off.
STATIC CONST PSCI_FUNCTION  mRequired[] = {
  { PSCI_CPU_SUSPEND_64, "CPU_SUSPEND"  },
  { PSCI_CPU_OFF,        "CPU_OFF"      },
  { PSCI_CPU_ON_64,      "CPU_ON"       },
  { PSCI_SYSTEM_OFF,     "SYSTEM_OFF"   },
  { PSCI_SYSTEM_RESET,   "SYSTEM_RESET" }
};

STATIC CHAR8                  mLog[LOG_CAPACITY];
STATIC UINTN                  mLogLen;
STATIC BOOLEAN                mLogFileStarted;
STATIC EFI_CPU_ARCH_PROTOCOL  *mCpu;
STATIC volatile BOOLEAN       mHvcFaulted;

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
          !EFI_ERROR (Root->Open (Root, &File, PSCI_LOG_FILE, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) {
        File->Delete (File);
      }
      mLogFileStarted = TRUE;
      if (!EFI_ERROR (Root->Open (Root, &File, PSCI_LOG_FILE,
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
PsciLog (
  IN CONST CHAR8  *Format,
  ...
  )
{
  VA_LIST  Args;

  VA_START (Args, Format);
  mLogLen += AsciiVSPrint (&mLog[mLogLen], LOG_CAPACITY - mLogLen, Format, Args);
  VA_END (Args);
}

// ---------------------------------------------------------------------------- PSCI calls

/**
  Step over an HVC instruction that the CPU rejects.  Any other exception goes back to the
  default handler: removing this one makes the instruction fault again there.
**/
STATIC
VOID
EFIAPI
HvcFaultHandler (
  IN CONST EFI_EXCEPTION_TYPE  Type,
  IN CONST EFI_SYSTEM_CONTEXT  Context
  )
{
  if (*(UINT32 *)(UINTN)Context.SystemContextAArch64->ELR != HVC_0_INSTRUCTION) {
    mCpu->RegisterInterruptHandler (mCpu, Type, NULL);
    return;
  }

  mHvcFaulted                         = TRUE;
  Context.SystemContextAArch64->ELR += INSTRUCTION_SIZE;
}

STATIC
INT32
PsciCall (
  IN PSCI_CONDUIT  Conduit,
  IN UINT32        Function,
  IN UINTN         Arg1
  )
{
  ARM_SMC_ARGS  Smc = { 0 };
  ARM_HVC_ARGS  Hvc = { 0 };

  if (Conduit == ConduitSmc) {
    Smc.Arg0 = Function;
    Smc.Arg1 = Arg1;
    ArmCallSmc (&Smc);
    return (INT32)Smc.Arg0;
  }

  Hvc.Arg0 = Function;
  Hvc.Arg1 = Arg1;
  ArmCallHvc (&Hvc);
  return (INT32)Hvc.Arg0;
}

STATIC
UINTN
CurrentExceptionLevel (
  VOID
  )
{
  UINTN  CurrentEl;

  __asm__ __volatile__ ("mrs %0, CurrentEL" : "=r" (CurrentEl));
  return (CurrentEl >> 2) & 3U;
}

// ---------------------------------------------------------------------------- the test

/**
  Ask one conduit about everything Windows needs, and about MEM_PROTECT.

  @param[in]  Conduit      SMC or HVC.
  @param[in]  Name         Conduit name for the log.
  @param[out] MemProtect   The PSCI_FEATURES answer for MEM_PROTECT (negative: not supported).

  @retval TRUE   PSCI 1.0 or later answers and lists every function in mRequired.
**/
STATIC
BOOLEAN
QueryConduit (
  IN  PSCI_CONDUIT  Conduit,
  IN  CONST CHAR8   *Name,
  OUT INT32         *MemProtect
  )
{
  INT32    Version;
  INT32    Answer;
  UINTN    I;
  BOOLEAN  Complete;

  *MemProtect = -1;
  PsciLog ("%a: next VERSION\r\n", Name);
  LogFlush ();
  Version = PsciCall (Conduit, PSCI_VERSION, 0);
  if (mHvcFaulted) {
    PsciLog ("%a: the CPU rejects the instruction\r\n", Name);
    return FALSE;
  }
  PsciLog ("%a: VERSION %08x\r\n", Name, (UINT32)Version);
  if (Version < PSCI_VERSION_1_0) {
    return FALSE;
  }

  Complete = TRUE;
  for (I = 0; I < ARRAY_SIZE (mRequired); I++) {
    Answer = PsciCall (Conduit, PSCI_FEATURES, mRequired[I].Function);
    PsciLog ("%a: FEATURES %a %d\r\n", Name, mRequired[I].Name, Answer);
    Complete = Complete && (Answer >= 0);
  }

  Answer = PsciCall (Conduit, PSCI_AFFINITY_INFO_64, ArmReadMpidr () & MPIDR_AFFINITY_MASK);
  PsciLog ("%a: AFFINITY_INFO of this core %d (0 = on)\r\n", Name, Answer);
  Complete = Complete && (Answer == PSCI_AFFINITY_ON);

  *MemProtect = PsciCall (Conduit, PSCI_FEATURES, PSCI_MEM_PROTECT);
  PsciLog ("%a: FEATURES MEM_PROTECT %d\r\n", Name, *MemProtect);
  return Complete;
}

/** Make the call Windows makes at shutdown.  TRUE when it is accepted. **/
STATIC
BOOLEAN
MemProtectOffWorks (
  IN PSCI_CONDUIT  Conduit,
  IN CONST CHAR8   *Name
  )
{
  INT32  Answer;

  PsciLog ("%a: next MEM_PROTECT(0)\r\n", Name);
  LogFlush ();
  Answer = PsciCall (Conduit, PSCI_MEM_PROTECT, 0);
  PsciLog ("%a: MEM_PROTECT(0) %d\r\n", Name, Answer);
  return Answer >= 0;
}

STATIC
VOID
TestHvc (
  VOID
  )
{
  EFI_STATUS  Status;
  INT32       MemProtect;
  BOOLEAN     Usable;

  Status = mCpu->RegisterInterruptHandler (mCpu, EXCEPT_AARCH64_SYNCHRONOUS_EXCEPTIONS, HvcFaultHandler);
  if (EFI_ERROR (Status)) {
    PsciLog ("RESULT not tested: no exception handler (%r)\r\n", Status);
    return;
  }

  Usable = QueryConduit (ConduitHvc, "HVC", &MemProtect);
  if (Usable && (MemProtect >= 0)) {
    Usable = MemProtectOffWorks (ConduitHvc, "HVC");
  }
  mCpu->RegisterInterruptHandler (mCpu, EXCEPT_AARCH64_SYNCHRONOUS_EXCEPTIONS, NULL);

  PsciLog ("RESULT HVC %a\r\n", Usable ? "looks USABLE for Windows" : "is NOT usable");
}

STATIC
VOID
EFIAPI
MunchPsciRun (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINTN  Level;
  INT32  MemProtect;

  gBS->CloseEvent (Event);

  Level = CurrentExceptionLevel ();
  PsciLog ("MunchPsci: conduit test at EL%u\r\n", (UINT32)Level);
  if (QueryConduit (ConduitSmc, "SMC", &MemProtect) && (MemProtect >= 0)) {
    MemProtectOffWorks (ConduitSmc, "SMC");
  }

  if (Level == EXCEPTION_LEVEL_1) {
    TestHvc ();
  } else {
    PsciLog ("RESULT not tested: HVC needs EL1\r\n");
  }
  LogFlush ();
}

/** Queue the test after the other ReadyToBoot handlers, which bring up the devices. **/
STATIC
VOID
EFIAPI
MunchPsciReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_EVENT  Run;

  gBS->CloseEvent (Event);
  if (!EFI_ERROR (gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, MunchPsciRun, NULL, &Run))) {
    gBS->SignalEvent (Run);
  }
}

EFI_STATUS
EFIAPI
MunchPsciDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Event;

  Status = gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&mCpu);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return gBS->CreateEventEx (
                EVT_NOTIFY_SIGNAL,
                TPL_CALLBACK,
                MunchPsciReadyToBoot,
                NULL,
                &gEfiEventReadyToBootGuid,
                &Event
                );
}
