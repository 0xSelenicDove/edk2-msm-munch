/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* speakers - the two speaker amps and the link that carries the sound to them. */
#pragma once

#include "platform.h"

// The audio processor must be running.  Sets both amps up, still off, and starts the link.  Call SpeakersClose
// afterwards, also after a failure.
bool SpeakersOpen(void);
bool SpeakersOn(void);                  // true if at least one amp is on
bool SpeakersHealthy(void);
void SpeakersOff(void);
void SpeakersClose(void);
