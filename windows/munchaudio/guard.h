/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * guard - keeps a driver that crashes the phone from doing it at every start of Windows.
 *
 * The guard is armed on disk before something risky and disarmed afterwards.  If it is still armed when the driver loads,
 * the last try ended in a crash.  munchaudio-setup.ps1 disarms it for another try.
 */
#pragma once

#include "platform.h"

// RegistryPath: as given to DriverEntry.
NTSTATUS GuardInit(PCUNICODE_STRING RegistryPath);
void     GuardFree(void);
bool     GuardIsArmed(void);
void     GuardArm(void);                // returns when it is on disk
void     GuardDisarm(void);

// True once after "munchaudio-setup.ps1 mictest".
bool     GuardTakeMicTest(void);
