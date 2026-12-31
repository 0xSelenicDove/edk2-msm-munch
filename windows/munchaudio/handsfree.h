/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * handsfree - talks to Windows' Bluetooth hands-free driver: which headset is connected, and its voice link.
 *
 * That driver has one interface for each paired headset, meant for the driver of the audio hardware (HFP "HCI bypass").
 */
#pragma once

#include "platform.h"
#include "worker.h"

// Wakes the worker whenever HandsfreeUpdate has something to do.
NTSTATUS HandsfreeOpen(PDRIVER_OBJECT Driver, WORKER *Worker);
void     HandsfreeClose(void);                  // after the worker has ended

// The rest is for the worker's thread only.
void     HandsfreeUpdate(void);
bool     HandsfreeIsConnected(void);
bool     HandsfreeOpenLink(void);               // takes up to some seconds
bool     HandsfreeLinkIsOpen(void);
void     HandsfreeCloseLink(void);
void     HandsfreeLetGo(void);                  // of all headsets; the next HandsfreeUpdate looks for them again
