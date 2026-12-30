/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * munchadsp - sound test on Xiaomi munch.  Started by hand, runs once: starts the audio processor (ADSP), plays a short
 * quiet tune from Windows memory (left, right, both) and switches everything off again.  The speaker amps run with the
 * booster off and a low gain.  Log: C:\Windows\Temp\munch-audio.log.
 */
#include "adsp.h"
#include "speakers.h"
#include "stream.h"
#include "tunecore.h"
#include "../munchuart/filelog.h"

#define FIRMWARE_FOLDER    L"\\??\\C:\\munch-audio\\adsp"
#define AVCS_GET_STATE     0x0001290CU
#define ANSWER_TIMEOUT_MS  1000U
#define SERVICE_START_MS   3000U

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD     AudioTestUnload;
KSTART_ROUTINE    AudioTestThread;

static PETHREAD mThread;

static bool WaitForServices(void)
{
    static APR_REPLY Reply;
    APR_MESSAGE      Message = { APR_SERVICE_CORE, 0, AVCS_GET_STATE, 0, { 0 } };
    ULONG64          End = NowMs() + SERVICE_START_MS;

    do {
        if (AdspCommand(&Message, ANSWER_TIMEOUT_MS, &Reply) && Reply.Opcode == AVCS_GET_STATE + 1 &&
            Reply.Length >= 4 && Reply.Words[0] != 0) {
            return true;
        }
        SleepMs(50);
    } while (NowMs() < End);
    return false;
}

static void PlayTune(void)
{
    // The stream runs silently before the amps go on and after they go off, so that nothing clicks.
    if (SpeakersOpen() && StreamStart() && SpeakersOn()) {
        (void)StreamPlay(TuneFill, SpeakersHealthy);
    }
    SpeakersOff();
    StreamStop();
    SpeakersClose();
}

static void PlayTest(void)
{
    bool Started = AdspStart(FIRMWARE_FOLDER);

    LogF("result: ADSP %s", Started ? "STARTED" : "not started");
    if (Started) {
        bool Ready = WaitForServices();

        LogF("result: audio service %s", Ready ? "READY" : "not ready");
        if (Ready) {
            PlayTune();
        }
    }
    AdspStop();
    StreamFree();
}

/* --- driver --- */

_Use_decl_annotations_
VOID AudioTestThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    LogF("munchadsp: start");
    PlayTest();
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
