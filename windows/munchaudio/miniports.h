/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* miniports - what Windows' audio port driver (PortCls) asks of a sound device. */
#pragma once

#define INITGUID
#include <ntddk.h>
#include <portcls.h>
#define _NEW_DELETE_OPERATORS_          // ours are in adapter.cpp
#include <stdunk.h>

extern "C" {
#include "headset.h"
#include "playback.h"
#include "playcore.h"
#include "recording.h"
#include "ring.h"
}

// Pins that connect the two filters.
#define WAVE_PIN_BRIDGE         1U      // of all four
#define TOPOLOGY_PIN_WAVE       0U
#define MIC_TOPOLOGY_PIN_WAVE   1U
#define HEADSET_PIN_WAVE        1U      // speaker and microphone

typedef enum { SoundSpeakers, SoundMicrophone, SoundHeadsetSpeaker, SoundHeadsetMicrophone } SOUND_END;

// Each returns a new object with one reference, or NULL.
PUNKNOWN NewWaveMiniport(SOUND_END End);
PUNKNOWN NewTopologyMiniport(bool Capture);
PUNKNOWN NewHeadsetTopologyMiniport(bool Capture);
