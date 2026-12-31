/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* hardware - the audio processor, shared by the speakers and the microphone.  It keeps running between two sounds. */
#pragma once

#include "platform.h"

// Starts it if necessary.  Call HardwareReturn afterwards, but only if this worked.
bool HardwareTake(void);
// Failed: it is started afresh the next time, unless somebody else still uses it.
void HardwareReturn(bool Failed);
// Only when nobody uses it.
void HardwareOff(void);
