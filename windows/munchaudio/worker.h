/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* worker - a thread that works when it is woken and can be put aside while the phone sleeps. */
#pragma once

#include "platform.h"

typedef struct {
    void        (*Work)(void);                  // must return soon after WorkerIsStopping becomes true
    PETHREAD      Thread;
    KEVENT        Wake;
    KEVENT        Idle;
    volatile LONG Quit;
    volatile LONG PowerOff;
} WORKER;

NTSTATUS WorkerOpen(WORKER *Worker, void (*Work)(void));
void     WorkerClose(WORKER *Worker);           // waits for the end; does nothing without a thread
void     WorkerWake(WORKER *Worker);
bool     WorkerIsStopping(WORKER *Worker);
// Off: returns when the work has stopped.  On: it goes on.
void     WorkerPower(WORKER *Worker, bool On);
