/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* firmwarecalls - ask the secure firmware, the power controller (AOP) and RPMh to start or stop the ADSP. */
#pragma once

#include "platform.h"

// Secure firmware, peripheral image loader.  True if the call worked and the firmware agreed.
bool PasIsSupported(void);
bool PasInitImage(ULONG64 MetadataAddress);
bool PasSetupMemory(ULONG64 Address, ULONG Size);
bool PasStart(void);
bool PasShutdown(void);

bool PowerOpen(void);
void PowerClose(void);
// Vote for the ADSP's supplies until it has made its own votes.  Nothing else in Windows on munch uses this
// voting slot; a power driver (PEP) would, and then this has to go through it.
bool PowerVoteRails(bool On);
bool PowerTellAop(bool On);
