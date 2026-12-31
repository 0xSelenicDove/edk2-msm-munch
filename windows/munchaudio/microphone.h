/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* microphone - switches the bottom microphone on, up to the audio processor's port AFE_PORT_MIC. */
#pragma once

#include "platform.h"

// The audio processor must be running.  Call MicrophoneClose afterwards, also after a failure.
bool MicrophoneOpen(void);
void MicrophoneClose(void);
