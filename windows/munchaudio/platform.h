/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* platform - register, file and time helpers shared by the parts that touch the hardware. */
#pragma once

#include <ntddk.h>
#include "types.h"

#define MUNCH_AUDIO_TAG  'AhcM'

// Registers and shared memory: strongly ordered.  Returns NULL on failure.
volatile UCHAR *MapDevice(ULONG64 Address, SIZE_T Size);
// Plain RAM that Windows does not own: uncached, any access size.
volatile UCHAR *MapReservedRam(ULONG64 Address, SIZE_T Size);
void            Unmap(volatile UCHAR *Base, SIZE_T Size);

ULONG   RegRead(volatile UCHAR *Base, ULONG Offset);
void    RegWrite(volatile UCHAR *Base, ULONG Offset, ULONG Value);

// For threads that may wait.  A lock starts as zero.
void    TakeLock(EX_PUSH_LOCK *Lock);
void    GiveLock(EX_PUSH_LOCK *Lock);

void    SleepMs(ULONG Ms);
ULONG64 NowMs(void);

// Reads a file completely into nonpaged pool.  Free it with ExFreePoolWithTag(..., MUNCH_AUDIO_TAG).
NTSTATUS ReadWholeFile(PCWSTR Folder, PCSTR Name, PUCHAR *Data, PULONG Length);
