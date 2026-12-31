/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* worker - see worker.h */
#include "worker.h"

static KSTART_ROUTINE WorkerThread;

_Use_decl_annotations_
static VOID WorkerThread(PVOID Context)
{
    WORKER *Worker = Context;

    (void)KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    while (ReadAcquire(&Worker->Quit) == 0) {
        (void)KeWaitForSingleObject(&Worker->Wake, Executive, KernelMode, FALSE, NULL);
        Worker->Work();
        if (ReadAcquire(&Worker->PowerOff) != 0) {
            (void)KeSetEvent(&Worker->Idle, IO_NO_INCREMENT, FALSE);
        }
    }
    (void)PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS WorkerOpen(WORKER *Worker, void (*Work)(void))
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE            Thread;
    NTSTATUS          Status;

    RtlZeroMemory(Worker, sizeof(*Worker));
    Worker->Work = Work;
    KeInitializeEvent(&Worker->Wake, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Worker->Idle, SynchronizationEvent, FALSE);
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, SYNCHRONIZE, &Attributes, NULL, NULL, WorkerThread, Worker);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    // Cannot fail: the handle is ours, valid and has the right access.
    NT_VERIFY(NT_SUCCESS(ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode,
                                                   (PVOID *)&Worker->Thread, NULL)));
    (void)ZwClose(Thread);
    return STATUS_SUCCESS;
}

void WorkerWake(WORKER *Worker)
{
    (void)KeSetEvent(&Worker->Wake, IO_NO_INCREMENT, FALSE);
}

bool WorkerIsStopping(WORKER *Worker)
{
    return ReadAcquire(&Worker->Quit) != 0 || ReadAcquire(&Worker->PowerOff) != 0;
}

void WorkerClose(WORKER *Worker)
{
    if (Worker->Thread == NULL) {
        return;
    }
    WriteRelease(&Worker->Quit, 1);
    WorkerWake(Worker);
    (void)KeWaitForSingleObject(Worker->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Worker->Thread);
    Worker->Thread = NULL;
}

void WorkerPower(WORKER *Worker, bool On)
{
    if (Worker->Thread == NULL || On == (ReadAcquire(&Worker->PowerOff) == 0)) {
        return;
    }
    KeClearEvent(&Worker->Idle);                // may be left over from an earlier time
    WriteRelease(&Worker->PowerOff, On ? 0 : 1);
    WorkerWake(Worker);
    if (!On) {
        (void)KeWaitForSingleObject(&Worker->Idle, Executive, KernelMode, FALSE, NULL);
    }
}
