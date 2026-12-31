/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* sound - see sound.h */
#include "sound.h"
#include "guard.h"
#include "hardware.h"
#include "playback.h"
#include "recording.h"
#include "../munchuart/filelog.h"

static bool mOpen;

static NTSTATUS Start(void)
{
    NTSTATUS Status;

    if (!HardwareTake()) {
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    HardwareReturn(false);
    Status = PlaybackOpen();
    if (NT_SUCCESS(Status)) {
        Status = RecordingOpen();
    }
    return Status;
}

NTSTATUS SoundOpen(void)
{
    NTSTATUS Status;

    if (mOpen) {
        return STATUS_SUCCESS;
    }
    if (GuardIsArmed()) {
        LogF("result: NOT STARTED, because the last start did not finish.  See README.md");
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    GuardArm();
    mOpen = true;
    Status = Start();
    if (!NT_SUCCESS(Status)) {
        SoundClose();
    }
    GuardDisarm();
    return Status;
}

void SoundClose(void)
{
    if (mOpen) {
        PlaybackClose();
        RecordingClose();
        HardwareOff();
        mOpen = false;
    }
}

void SoundPower(bool On)
{
    if (!mOpen) {
        return;
    }
    PlaybackPower(On);
    RecordingPower(On);
    if (!On) {
        HardwareOff();
    }
}
