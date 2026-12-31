/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* swrcore - Qualcomm's SoundWire master (version 1.5.1): start the bus, list the chips on it, read their registers. */
#pragma once

#include "types.h"

#define SWR_REGISTERS     0x2000U
#define SWR_MAX_DEVICES   11U
#define SWR_WCD938X_TX    0x230217010D00ULL     // the microphone half of the codec, as munch's Android names it

typedef struct {
    void     *Context;
    uint32_t (*Read)(void *Context, uint32_t Offset);
    void     (*Write)(void *Context, uint32_t Offset, uint32_t Value);
    void     (*PauseUs)(void *Context, uint32_t Us);
} SWR_IO;

typedef struct {
    const SWR_IO *Io;
    uint32_t      Command;                      // number of the last command, 1 to 14
} SWR_BUS;

// The bus clock must be there.  Returns false if this is not a master that we know.
bool SwrStart(SWR_BUS *Bus, const SWR_IO *Io, uint32_t *Version);
// Address of the chip with this number, 1 to SWR_MAX_DEVICES.  0: nobody there.
uint64_t SwrDevice(const SWR_BUS *Bus, uint32_t Number);
// Waits until the chip has a number.  0: it did not come.
uint32_t SwrFind(const SWR_BUS *Bus, uint64_t Address);
bool SwrReadChip(SWR_BUS *Bus, uint32_t Number, uint16_t Register, uint8_t *Value);
bool SwrWriteChip(SWR_BUS *Bus, uint32_t Number, uint16_t Register, uint8_t Value);
#define SWR_MIC_PORT  0x1224U                   // the port's setting in the master, for the log
// Carries the first channel of the microphone chip's port 1 to the master's port 2.  Only once after SwrStart.
bool SwrConnectMic(SWR_BUS *Bus, uint32_t Number);
