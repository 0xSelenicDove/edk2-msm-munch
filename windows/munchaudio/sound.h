/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* sound - speakers, microphone and Bluetooth headset together: start, stop and power. */
#pragma once

#include "platform.h"

// Starts the audio processor once to see that it works.  Does nothing if it is already open.
NTSTATUS SoundOpen(PDRIVER_OBJECT Driver);
void     SoundClose(void);
// Off: returns when the audio processor is stopped.  On: it starts again with the next sound.
void     SoundPower(bool On);
