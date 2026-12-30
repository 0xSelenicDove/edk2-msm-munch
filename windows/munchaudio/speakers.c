/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* speakers - see speakers.h */
#include "speakers.h"
#include "adsp.h"
#include "afecore.h"
#include "ampbus.h"
#include "ampsetup.h"
#include "../munchuart/filelog.h"

#define TLMM_WEST    0x0F100000ULL
#define PIN_SIZE     0x1000U
#define PIN_CONFIG   0x0U

typedef struct {
    PCSTR Name;
    UCHAR Address;
    UCHAR Slot;                         // 0: left, 1: right
    bool  Ready;
    bool  On;
} SPEAKER;

typedef struct {
    ULONG           Pin;
    ULONG           Config;
    volatile UCHAR *Registers;
    ULONG           OldConfig;
} LINK_PIN;

static SPEAKER mSpeakers[] = { { "top", AMP_TOP, 0, false, false }, { "bottom", AMP_BOTTOM, 1, false, false } };

// Clock, sync and data to the amps, 8 mA, driven by the ADSP.
static LINK_PIN mLinkPins[] = {
    { 133, (1U << 2) | (3U << 6) | (1U << 9), NULL, 0 },
    { 135, (1U << 2) | (3U << 6) | (1U << 9), NULL, 0 },
    { 137, (3U << 2) | (3U << 6), NULL, 0 },
};

static bool mClockOn;
static bool mPortOn;

static bool OpenLinkPins(void)
{
    ULONG I;

    for (I = 0; I < ARRAYSIZE(mLinkPins); I++) {
        LINK_PIN *Pin = &mLinkPins[I];

        Pin->Registers = MapDevice(TLMM_WEST + (ULONG64)Pin->Pin * PIN_SIZE, PIN_SIZE);
        if (Pin->Registers == NULL) {
            return false;
        }
        Pin->OldConfig = RegRead(Pin->Registers, PIN_CONFIG);
        RegWrite(Pin->Registers, PIN_CONFIG, Pin->Config);
    }
    return true;
}

static void CloseLinkPins(void)
{
    ULONG I;

    for (I = 0; I < ARRAYSIZE(mLinkPins); I++) {
        LINK_PIN *Pin = &mLinkPins[I];

        if (Pin->Registers != NULL) {
            RegWrite(Pin->Registers, PIN_CONFIG, Pin->OldConfig);
            Unmap(Pin->Registers, PIN_SIZE);
            Pin->Registers = NULL;
        }
    }
}

static AMP_IO AmpIo(SPEAKER *Speaker)
{
    AMP_IO Io = { &Speaker->Address, AmpBusRead, AmpBusWrite, AmpBusPauseMs };

    return Io;
}

static void SetUp(SPEAKER *Speaker)
{
    AMP_IO Io = AmpIo(Speaker);
    USHORT Revision = 0;

    Speaker->Ready = AmpBusRead(&Speaker->Address, AMP_REVISION, &Revision) && (Revision & 0xFF) == AMP_TFA9874 &&
                     AmpConfigure(&Io, Speaker->Slot, AMP_GAIN_TEST);
    LogF("result: amp %s (0x%02x) %s, revision 0x%04x", Speaker->Name, Speaker->Address,
         Speaker->Ready ? "set up, booster off" : "SETUP FAILED, not used", Revision);
}

static void LogStatus(const SPEAKER *Speaker, PCSTR What, const AMP_STATUS *Status)
{
    LogF("amp %s: %s, control 0x%04x alarms 0x%04x state 0x%04x", Speaker->Name, What, Status->Control, Status->Alarms,
         Status->State);
}

bool SpeakersOpen(void)
{
    ULONG I;

    if (!AmpBusOpen()) {
        return false;
    }
    // Both amps are set up and off before the link starts, so nothing can be heard from it.
    for (I = 0; I < ARRAYSIZE(mSpeakers); I++) {
        SetUp(&mSpeakers[I]);
    }
    if ((!mSpeakers[0].Ready && !mSpeakers[1].Ready) || !OpenLinkPins()) {
        return false;
    }
    mClockOn = AdspRequest("speaker clock", AfeSpeakerClock(true), 0, NULL);
    mPortOn = mClockOn && AdspRequest("speaker format", AfeSpeakerFormat(), 0, NULL) &&
              AdspRequest("speaker port", AfeSpeakerPort(true), 0, NULL);
    return mPortOn;
}

bool SpeakersOn(void)
{
    bool  Any = false;
    ULONG I;

    for (I = 0; I < ARRAYSIZE(mSpeakers); I++) {
        AMP_IO     Io = AmpIo(&mSpeakers[I]);
        AMP_STATUS Status = { 0 };

        if (mSpeakers[I].Ready) {
            mSpeakers[I].On = AmpPowerUp(&Io, &Status);
            LogStatus(&mSpeakers[I], mSpeakers[I].On ? "on" : "DID NOT START", &Status);
            Any = Any || mSpeakers[I].On;
        }
    }
    return Any;
}

bool SpeakersHealthy(void)
{
    bool  Healthy = true;
    ULONG I;

    for (I = 0; I < ARRAYSIZE(mSpeakers); I++) {
        AMP_IO     Io = AmpIo(&mSpeakers[I]);
        AMP_STATUS Status = { 0 };

        if (mSpeakers[I].On && !AmpIsHealthy(&Io, &Status)) {
            LogStatus(&mSpeakers[I], "FAULT", &Status);
            Healthy = false;
        }
    }
    return Healthy;
}

void SpeakersOff(void)
{
    ULONG I;

    for (I = 0; I < ARRAYSIZE(mSpeakers); I++) {
        AMP_IO Io = AmpIo(&mSpeakers[I]);

        if (mSpeakers[I].On) {
            LogF("amp %s: %s", mSpeakers[I].Name, AmpPowerDown(&Io) ? "off" : "DID NOT SWITCH OFF");
            mSpeakers[I].On = false;
        }
    }
}

void SpeakersClose(void)
{
    SpeakersOff();
    if (mPortOn) {
        (void)AdspRequest("speaker port stop", AfeSpeakerPort(false), 0, NULL);
    }
    if (mClockOn) {
        (void)AdspRequest("speaker clock stop", AfeSpeakerClock(false), 0, NULL);
    }
    mPortOn = false;
    mClockOn = false;
    CloseLinkPins();
    AmpBusClose();
}
