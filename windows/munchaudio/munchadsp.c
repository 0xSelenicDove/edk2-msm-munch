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

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD     AudioTestUnload;
KSTART_ROUTINE    AudioTestThread;

static PETHREAD mThread;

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
        bool Ready = AdspWaitForServices();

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
