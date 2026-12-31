/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* hardware - see hardware.h */
#include "hardware.h"
#include "adsp.h"
#include "capture.h"
#include "stream.h"
#include "../munchuart/filelog.h"

#define FIRMWARE_FOLDER  L"\\SystemRoot\\System32\\drivers\\munch-audio"

static EX_PUSH_LOCK mLock;
static ULONG        mUsers;
static bool         mOn;

// The caller holds the lock.
static void Off(void)
{
    if (mOn) {
        AdspStop();
        StreamFree();
        CaptureFree();
        mOn = false;
    }
}

// The caller holds the lock.
static bool On(void)
{
    if (mOn) {
        return true;
    }
    mOn = true;                                 // it has to be stopped after a failure, too
    if (AdspStart(FIRMWARE_FOLDER) && AdspWaitForServices()) {
        LogF("result: audio processor READY");
        return true;
    }
    LogF("result: audio processor DID NOT START");
    Off();
    return false;
}

bool HardwareTake(void)
{
    bool Ok;

    TakeLock(&mLock);
    Ok = On();
    mUsers += Ok ? 1U : 0;
    GiveLock(&mLock);
    return Ok;
}

void HardwareReturn(bool Failed)
{
    TakeLock(&mLock);
    mUsers--;
    if (Failed && mUsers == 0) {
        Off();
    }
    GiveLock(&mLock);
}

void HardwareOff(void)
{
    TakeLock(&mLock);
    Off();
    GiveLock(&mLock);
}
