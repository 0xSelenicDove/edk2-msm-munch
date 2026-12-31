/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* sound - speakers and microphone together: start, stop and power. */
#pragma once

#include "platform.h"

// Starts the audio processor once to see that it works.  Does nothing if it is already open.
NTSTATUS SoundOpen(void);
void     SoundClose(void);
// Off: returns when the audio processor is stopped.  On: it starts again with the next sound.
void     SoundPower(bool On);
