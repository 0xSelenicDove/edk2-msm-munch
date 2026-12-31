/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* micchip - switches on the bottom microphone in the WCD938x: its voltage, the amplifier and the converter ADC1. */
#pragma once

#include "swrcore.h"

// The chip must come fresh out of reset, and resetting it switches everything off again.
bool MicChipOn(SWR_BUS *Bus, uint32_t Number);
