/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * munchadsp - first sound on Xiaomi munch.  Started by hand, runs once: starts the audio processor (ADSP), sets up the
 * speaker amps with the booster off and a low gain, plays two short beeps on the top and two on the bottom speaker,
 * and switches everything off again.  Log: C:\Windows\Temp\munch-audio.log.
 */
#include "adsp.h"
#include "afecore.h"
#include "ampbus.h"
#include "ampsetup.h"
#include "../munchuart/filelog.h"

#define FIRMWARE_FOLDER    L"\\??\\C:\\munch-audio\\adsp"

#define TLMM_WEST          0x0F100000ULL
#define TLMM_NORTH         0x0F900000ULL
#define PIN_SIZE           0x1000U
#define PIN_CONFIG         0x0U
#define PIN_IO             0x4U
#define PIN_IO_IN          (1U << 0)
#define PIN_AMP_TOP_RESET  114U
#define PIN_AMP_LOW_RESET  140U

#define AVCS_GET_STATE     0x0001290CU
#define APR_BASIC_ANSWER   0x000110E8U
#define ANSWER_TIMEOUT_MS  1000U
#define SERVICE_START_MS   3000U
#define LOGGED_WORDS       8U
#define BEEP_MS            300U
#define BEEP_GAP_MS        250U
#define BEEP_GAIN_1        0x0200U
#define BEEP_GAIN_2        0x0800U          // the most that afecore.c lets through

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD     AudioTestUnload;
KSTART_ROUTINE    AudioTestThread;

typedef struct {
    PCSTR Name;
    UCHAR Address;
    UCHAR Slot;                         // 0: left, 1: right
} TEST_AMP;

typedef struct {
    ULONG           Pin;
    ULONG           Config;
    volatile UCHAR *Registers;
    ULONG           OldConfig;
} LINK_PIN;

static const TEST_AMP mAmps[] = { { "top", AMP_TOP, 0 }, { "bottom", AMP_BOTTOM, 1 } };

// Clock, sync and data to the amps, 8 mA, driven by the ADSP.
static LINK_PIN mLinkPins[] = {
    { 133, (1U << 2) | (3U << 6) | (1U << 9), NULL, 0 },
    { 135, (1U << 2) | (3U << 6) | (1U << 9), NULL, 0 },
    { 137, (3U << 2) | (3U << 6), NULL, 0 },
};

static PETHREAD mThread;

/* --- amps --- */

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

static bool CheckAmp(const TEST_AMP *Amp)
{
    USHORT Revision = 0;
    bool   Found;

    Found = AmpBusRead((void *)&Amp->Address, AMP_REVISION, &Revision) && (Revision & 0xFF) == AMP_TFA9874;
    LogF("result: amp %s (0x%02x) %s, revision 0x%04x", Amp->Name, Amp->Address, Found ? "found" : "NOT FOUND",
         Revision);
    return Found;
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

/* --- tone --- */

static bool SendAfe(PCSTR Name, AFE_MESSAGE Message)
{
    static APR_REPLY Reply;
    bool             Ok;

    RtlZeroMemory(&Reply, sizeof(Reply));
    Ok = AdspCommand(AFE_SERVICE, Message.Opcode, Message.Words, Message.Length, ANSWER_TIMEOUT_MS, &Reply) &&
         Reply.Opcode == APR_BASIC_ANSWER && Reply.Length >= 8 && Reply.Words[0] == Message.Opcode && Reply.Words[1] == 0;
    LogF("%s: %s (answer 0x%08x, 0x%x, 0x%x)", Name, Ok ? "ok" : "REFUSED", Reply.Opcode, Reply.Words[0],
         Reply.Words[1]);
    return Ok;
}

static bool OpenLinkPins(void)
{
    ULONG I;

    for (I = 0; I < ARRAYSIZE(mLinkPins); I++) {
        LINK_PIN *Pin = &mLinkPins[I];

        Pin->Registers = MapDevice(TLMM_WEST + (ULONG64)Pin->Pin * PIN_SIZE, PIN_SIZE);
        if (Pin->Registers == NULL) {
            return false;
        }
        Pin->OldConfig = RegRead(Pin->Registers, PIN_CONFIG);
        RegWrite(Pin->Registers, PIN_CONFIG, Pin->Config);
    }
    return true;
}

static void CloseLinkPins(void)
{
    ULONG I;

    for (I = 0; I < ARRAYSIZE(mLinkPins); I++) {
        LINK_PIN *Pin = &mLinkPins[I];

        if (Pin->Registers != NULL) {
            RegWrite(Pin->Registers, PIN_CONFIG, Pin->OldConfig);
            Unmap(Pin->Registers, PIN_SIZE);
            Pin->Registers = NULL;
        }
    }
}

static AMP_IO AmpIo(const TEST_AMP *Amp)
{
    AMP_IO Io = { (void *)&Amp->Address, AmpBusRead, AmpBusWrite, AmpBusPauseMs };

    return Io;
}

static bool Beep(const TEST_AMP *Amp, const AMP_IO *Io, ULONG Gain)
{
    AMP_STATUS Status;
    bool       Sent = SendAfe("tone", AfeSpeakerTone(BEEP_MS, Gain));
    bool       Healthy;

    SleepMs(BEEP_MS / 2);
    Healthy = AmpIsHealthy(Io, &Status);
    LogF("result: amp %s, tone gain 0x%lx %s, amp %s, control 0x%04x alarms 0x%04x state 0x%04x", Amp->Name, Gain,
         Sent ? "sent" : "NOT SENT", Healthy ? "healthy" : "FAULT", Status.Control, Status.Alarms, Status.State);
    if (Healthy) {
        SleepMs(BEEP_MS / 2 + BEEP_GAP_MS);
    }
    return Sent && Healthy;
}

static void PlayOn(const TEST_AMP *Amp)
{
    AMP_IO     Io = AmpIo(Amp);
    AMP_STATUS Status;

    if (!AmpPowerUp(&Io, &Status)) {
        LogF("result: amp %s DID NOT START, control 0x%04x alarms 0x%04x state 0x%04x", Amp->Name, Status.Control,
             Status.Alarms, Status.State);
        return;
    }
    if (Beep(Amp, &Io, BEEP_GAIN_1)) {
        (void)Beep(Amp, &Io, BEEP_GAIN_2);
    }
    LogF("amp %s: %s", Amp->Name, AmpPowerDown(&Io) ? "off" : "DID NOT SWITCH OFF");
}

static void PlayTones(void)
{
    bool  Ready[ARRAYSIZE(mAmps)];
    ULONG I;

    // Both amps are set up and off before the link starts, so nothing can be heard from it.
    for (I = 0; I < ARRAYSIZE(mAmps); I++) {
        AMP_IO Io = AmpIo(&mAmps[I]);

        Ready[I] = CheckAmp(&mAmps[I]) && AmpConfigure(&Io, mAmps[I].Slot, AMP_GAIN_TEST);
        LogF("amp %s: %s", mAmps[I].Name, Ready[I] ? "set up, booster off" : "SETUP FAILED, not used");
    }
    if ((Ready[0] || Ready[1]) && OpenLinkPins() && SendAfe("speaker clock", AfeSpeakerClock(true))) {
        if (SendAfe("speaker format", AfeSpeakerFormat()) && SendAfe("speaker port", AfeSpeakerPort(true))) {
            for (I = 0; I < ARRAYSIZE(mAmps); I++) {
                if (Ready[I]) {
                    PlayOn(&mAmps[I]);
                }
            }
            (void)SendAfe("speaker port stop", AfeSpeakerPort(false));
        }
        (void)SendAfe("speaker clock stop", AfeSpeakerClock(false));
    }
    CloseLinkPins();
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
        if (Ready && AmpBusOpen()) {
            PlayTones();
        }
        AmpBusClose();
    }
    AdspStop();
}

/* --- driver --- */

_Use_decl_annotations_
VOID AudioTestThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    LogF("munchadsp: start");
    LogPin("top amp reset", TLMM_NORTH, PIN_AMP_TOP_RESET);
    LogPin("bottom amp reset", TLMM_WEST, PIN_AMP_LOW_RESET);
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
    // Cannot fail: the handle is ours, valid and has the right access.
    NT_VERIFY(NT_SUCCESS(ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&mThread,
                                                   NULL)));
    (void)ZwClose(Thread);
    Driver->DriverUnload = AudioTestUnload;
    return STATUS_SUCCESS;
}
