/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* micprobe - asks the microphone chip (WCD938x) who it is.  Records nothing. */
#pragma once

#include "platform.h"

// The audio processor must be running, and nobody else may talk to it meanwhile.  Everything is off again afterwards.
void MicProbe(void);
