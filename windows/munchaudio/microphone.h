/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* microphone - switches the bottom microphone on, up to the audio processor's port AFE_PORT_MIC. */
#pragma once

#include "platform.h"

// The audio processor must be running.  The microphone starts muted: unmute it after 300 ms, when it has settled.
// Call MicrophoneClose afterwards, also after a failure.
bool MicrophoneOpen(void);
void MicrophoneUnmute(void);
void MicrophoneClose(void);
