/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* mictest - records five seconds into MIC_TEST_FILE and logs how loud they are. */
#pragma once

#include "platform.h"

#define MIC_TEST_FILE  L"\\SystemRoot\\Temp\\munch-mic-test.wav"

// The audio processor must be running, and nobody else may talk to it meanwhile.  Everything is off again afterwards.
void MicTest(void);
