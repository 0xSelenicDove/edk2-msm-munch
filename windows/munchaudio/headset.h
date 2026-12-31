/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * headset - speaker and microphone of a Bluetooth headset: 8 kHz, 16 bit, mono.
 *
 * The sound comes and goes through munchuart (see munchvoice.h), as long as a voice link is open.  The link is opened
 * when Windows plays or records and closed soon afterwards, because music stops while it is open.
 */
#pragma once

#include "platform.h"
#include "playcore.h"

extern const PLAY_FORMAT HeadsetFormat;

NTSTATUS HeadsetOpen(PDRIVER_OBJECT Driver);
void     HeadsetClose(void);
void     HeadsetPower(bool On);                 // off: returns when the link is closed

bool     HeadsetIsConnected(void);
void     HeadsetJackChanged(void);              // in headsettopology.cpp: tells Windows to ask again

// See ring.h.
void     HeadsetPlayAttach(void *Ring, ULONG Size);
void     HeadsetPlayDetach(const void *Ring);
void     HeadsetPlayRewind(void);
ULONG    HeadsetPlayPosition(void);
void     HeadsetRecordAttach(void *Ring, ULONG Size);
void     HeadsetRecordDetach(const void *Ring);
void     HeadsetRecordRewind(void);
ULONG    HeadsetRecordPosition(void);
