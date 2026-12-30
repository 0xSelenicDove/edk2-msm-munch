/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * munchadsp - one silent test of the parts that sound needs on Xiaomi munch.  Started by hand, runs once:
 * reads the ID of the two speaker amps, starts the audio processor (ADSP), asks its audio service for its state and
 * version, and shuts it down again.  Log: C:\Windows\Temp\munch-audio.log.
 */
#include "adsp.h"
#include "ampcore.h"
#include "../munchuart/filelog.h"

#define FIRMWARE_FOLDER    L"\\??\\C:\\munch-audio\\adsp"

#define TLMM_WEST          0x0F100000ULL
#define TLMM_NORTH         0x0F900000ULL
#define PIN_SIZE           0x1000U
#define PIN_CONFIG         0x0U
#define PIN_IO             0x4U
#define PIN_IO_IN          (1U << 0)
#define PIN_PULL_UP        3U               // GPIO function, input, 2 mA
#define PIN_OUTPUT         (1U << 9)
#define PIN_AMP_DATA       119U
#define PIN_AMP_CLOCK      120U
#define PIN_AMP_TOP_RESET  114U
#define PIN_AMP_LOW_RESET  140U
#define QUARTER_BIT_US     5U               // 50 kHz

#define AVCS_GET_STATE     0x0001290CU
#define AVCS_GET_VERSIONS  0x00012905U
#define ANSWER_TIMEOUT_MS  1000U
#define SERVICE_START_MS   3000U
#define LOGGED_WORDS       8U

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD     AudioTestUnload;
KSTART_ROUTINE    AudioTestThread;

typedef struct {
    volatile UCHAR *Data;
    volatile UCHAR *Clock;
} AMP_BUS;

static PETHREAD mThread;

/* --- amps --- */

static void Drive(volatile UCHAR *Pin, bool Released)
{
    RegWrite(Pin, PIN_CONFIG, PIN_PULL_UP | (Released ? 0 : PIN_OUTPUT));
}

static void AmpSetClock(void *Context, bool Released)
{
    Drive(((AMP_BUS *)Context)->Clock, Released);
}

static void AmpSetData(void *Context, bool Released)
{
    Drive(((AMP_BUS *)Context)->Data, Released);
}

static bool AmpClock(void *Context)
{
    return (RegRead(((AMP_BUS *)Context)->Clock, PIN_IO) & PIN_IO_IN) != 0;
}

static bool AmpData(void *Context)
{
    return (RegRead(((AMP_BUS *)Context)->Data, PIN_IO) & PIN_IO_IN) != 0;
}

static void AmpPause(void *Context)
{
    UNREFERENCED_PARAMETER(Context);
    KeStallExecutionProcessor(QUARTER_BIT_US);
}

static void LogPin(PCSTR Name, ULONG64 Bank, ULONG Pin)
{
    volatile UCHAR *Registers = MapDevice(Bank + (ULONG64)Pin * PIN_SIZE, PIN_SIZE);

    if (Registers == NULL) {
        return;
    }
    LogF("pin %lu (%s): config 0x%x, level %lu", Pin, Name, RegRead(Registers, PIN_CONFIG),
         RegRead(Registers, PIN_IO) & PIN_IO_IN);
    Unmap(Registers, PIN_SIZE);
}

static void ReadAmp(const AMP_PINS *Pins, PCSTR Name, UCHAR Address)
{
    static const PCSTR Results[] = { "answered", "NO ANSWER", "BUS STUCK" };
    USHORT             Revision = 0;
    AMP_RESULT         Result = AmpRead(Pins, Address, AMP_REVISION, &Revision);

    LogF("result: amp %s (0x%02x) %s, revision 0x%04x%s", Name, Address, Results[Result], Revision,
         Result == AMP_OK && (Revision & 0xFF) == AMP_TFA9874 ? " = TFA9874" : "");
}

static void CheckAmps(void)
{
    AMP_BUS  Bus;
    AMP_PINS Pins = { &Bus, AmpSetClock, AmpSetData, AmpClock, AmpData, AmpPause };

    LogPin("top amp reset", TLMM_NORTH, PIN_AMP_TOP_RESET);
    LogPin("bottom amp reset", TLMM_WEST, PIN_AMP_LOW_RESET);
    Bus.Data = MapDevice(TLMM_NORTH + (ULONG64)PIN_AMP_DATA * PIN_SIZE, PIN_SIZE);
    Bus.Clock = MapDevice(TLMM_NORTH + (ULONG64)PIN_AMP_CLOCK * PIN_SIZE, PIN_SIZE);
    if (Bus.Data != NULL && Bus.Clock != NULL) {
        ULONG DataConfig = RegRead(Bus.Data, PIN_CONFIG);
        ULONG DataIo = RegRead(Bus.Data, PIN_IO);
        ULONG ClockConfig = RegRead(Bus.Clock, PIN_CONFIG);
        ULONG ClockIo = RegRead(Bus.Clock, PIN_IO);

        // Released first, then the output value: the lines are only ever pulled low, never driven high.
        Drive(Bus.Data, true);
        Drive(Bus.Clock, true);
        RegWrite(Bus.Data, PIN_IO, 0);
        RegWrite(Bus.Clock, PIN_IO, 0);
        ReadAmp(&Pins, "top", AMP_TOP);
        ReadAmp(&Pins, "bottom", AMP_BOTTOM);
        RegWrite(Bus.Data, PIN_IO, DataIo);
        RegWrite(Bus.Clock, PIN_IO, ClockIo);
        RegWrite(Bus.Data, PIN_CONFIG, DataConfig);
        RegWrite(Bus.Clock, PIN_CONFIG, ClockConfig);
    }
    Unmap(Bus.Data, PIN_SIZE);
    Unmap(Bus.Clock, PIN_SIZE);
}

/* --- audio processor --- */

static void LogReply(PCSTR Name, const APR_REPLY *Reply)
{
    ULONG Words = min(Reply->Length / 4, LOGGED_WORDS);
    ULONG I;

    LogF("%s: answer 0x%08x, %lu bytes", Name, Reply->Opcode, Reply->Length);
    for (I = 0; I < Words; I++) {
        LogF("  [%lu] 0x%08x", I, Reply->Words[I]);
    }
}

static bool WaitForServices(APR_REPLY *Reply)
{
    ULONG64 End = NowMs() + SERVICE_START_MS;

    do {
        if (AdspCommand(APR_SERVICE_CORE, AVCS_GET_STATE, NULL, 0, ANSWER_TIMEOUT_MS, Reply) &&
            Reply->Opcode == AVCS_GET_STATE + 1 && Reply->Length >= 4 && Reply->Words[0] != 0) {
            return true;
        }
        SleepMs(50);
    } while (NowMs() < End);
    return false;
}

static void CheckAdsp(void)
{
    static APR_REPLY Reply;
    bool             Started = AdspStart(FIRMWARE_FOLDER);

    LogF("result: ADSP %s", Started ? "STARTED" : "not started");
    if (Started) {
        bool Ready = WaitForServices(&Reply);

        LogReply("state", &Reply);
        LogF("result: audio service %s", Ready ? "READY" : "not ready");
        if (AdspCommand(APR_SERVICE_CORE, AVCS_GET_VERSIONS, NULL, 0, ANSWER_TIMEOUT_MS, &Reply)) {
            LogReply("versions", &Reply);
        }
    }
    AdspStop();
}

/* --- driver --- */

_Use_decl_annotations_
VOID AudioTestThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    LogF("munchadsp: start, built " __DATE__ " " __TIME__);
    CheckAmps();
    CheckAdsp();
    LogF("result: finished");
    (void)PsTerminateSystemThread(STATUS_SUCCESS);
}

_Use_decl_annotations_
VOID AudioTestUnload(PDRIVER_OBJECT Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    (void)KeWaitForSingleObject(mThread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(mThread);
}

_Use_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE            Thread;
    NTSTATUS          Status;

    UNREFERENCED_PARAMETER(RegistryPath);
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, SYNCHRONIZE, &Attributes, NULL, NULL, AudioTestThread, NULL);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&mThread, NULL);
    if (!NT_SUCCESS(Status)) {
        // Without the object nothing can wait for the thread later, so wait for it here.
        (void)ZwWaitForSingleObject(Thread, FALSE, NULL);
        (void)ZwClose(Thread);
        return Status;
    }
    (void)ZwClose(Thread);
    Driver->DriverUnload = AudioTestUnload;
    return STATUS_SUCCESS;
}
