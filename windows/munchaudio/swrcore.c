/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* swrcore - see swrcore.h.  Registers and order of the steps: Linux drivers/soundwire/qcom.c */
#include "swrcore.h"

#define VERSION           0x0000U
#define VERSION_1_5_1     0x01050001U
#define CONFIG            0x0004U
#define CONFIG_ON         3U                    // enable, interrupts as pulses
#define INTERRUPT_CLEAR   0x0208U
#define READ_COMMAND      0x0304U
#define FIFO_STATUS       0x030CU
#define FIFO_CONFIG       0x0314U
#define FIFO_RETRIES      0x80000007U           // seven, then go on with the next command
#define READ_FIFO         0x0318U
#define READ_FIFO_DEPTH   32U
#define AUTO_NUMBERS      0x0500U               // the master gives the chips their numbers
#define DEVICE_ID(Number) (0x0530U + 8U * (Number))
#define FRAME             0x101CU
#define FRAME_50_BY_16    ((1U << 3) | 7U)
#define BUS_CONTROL       0x1044U
#define BUS_CLOCK_START   2U
#define BUS_CONFIG        0x1048U
#define PING_DISTANCE     (0x1FU << 17)
#define DEVICE_STATUS     0x1090U               // two bits per chip, 0: absent
#define LAST_COMMAND      14U
#define READ_TRIES        5U
#define ANSWER_POLLS      60U
#define POLL_US           50U
#define FIND_POLLS        100U
#define FIND_POLL_US      1000U

static uint32_t Read(const SWR_BUS *Bus, uint32_t Offset)
{
    return Bus->Io->Read(Bus->Io->Context, Offset);
}

static void Write(const SWR_BUS *Bus, uint32_t Offset, uint32_t Value)
{
    Bus->Io->Write(Bus->Io->Context, Offset, Value);
}

bool SwrStart(SWR_BUS *Bus, const SWR_IO *Io, uint32_t *Version)
{
    Bus->Io = Io;
    Bus->Command = 0;
    *Version = Read(Bus, VERSION);
    if (*Version != VERSION_1_5_1) {
        return false;
    }
    Write(Bus, FRAME, FRAME_50_BY_16);
    Write(Bus, AUTO_NUMBERS, 1U);
    Write(Bus, BUS_CONFIG, (Read(Bus, BUS_CONFIG) & ~PING_DISTANCE) | PING_DISTANCE);
    Write(Bus, BUS_CONTROL, BUS_CLOCK_START);
    Write(Bus, FIFO_CONFIG, FIFO_RETRIES);
    Write(Bus, INTERRUPT_CLEAR, UINT32_MAX);
    Write(Bus, CONFIG, CONFIG_ON);
    return true;
}

// The address is in the registers with its highest byte first.
static uint64_t Address(uint32_t First, uint32_t Second)
{
    uint64_t Value = 0;
    uint32_t I;

    for (I = 0; I < 4U; I++) {
        Value = (Value << 8) | ((First >> (8U * I)) & 0xFFU);
    }
    for (I = 0; I < 2U; I++) {
        Value = (Value << 8) | ((Second >> (8U * I)) & 0xFFU);
    }
    return Value;
}

uint64_t SwrDevice(const SWR_BUS *Bus, uint32_t Number)
{
    if (Number == 0 || Number > SWR_MAX_DEVICES || ((Read(Bus, DEVICE_STATUS) >> (2U * Number)) & 3U) == 0) {
        return 0;
    }
    return Address(Read(Bus, DEVICE_ID(Number)), Read(Bus, DEVICE_ID(Number) + 4U));
}

uint32_t SwrFind(const SWR_BUS *Bus, uint64_t Wanted)
{
    uint32_t Poll;
    uint32_t Number;

    for (Poll = 0; Poll < FIND_POLLS; Poll++) {
        for (Number = 1U; Number <= SWR_MAX_DEVICES; Number++) {
            if (SwrDevice(Bus, Number) == Wanted) {
                return Number;
            }
        }
        Bus->Io->PauseUs(Bus->Io->Context, FIND_POLL_US);
    }
    return 0;
}

static bool HasAnswer(const SWR_BUS *Bus)
{
    return ((Read(Bus, FIFO_STATUS) >> 16) & 0x1FU) != 0;
}

static bool ReadOnce(SWR_BUS *Bus, uint32_t Number, uint16_t Register, uint8_t *Value)
{
    uint32_t Poll;
    uint32_t Answer;

    for (Poll = 0; Poll < READ_FIFO_DEPTH && HasAnswer(Bus); Poll++) {
        (void)Read(Bus, READ_FIFO);
    }
    Bus->Command = Bus->Command % LAST_COMMAND + 1U;
    Write(Bus, READ_COMMAND, Register | (Bus->Command << 16) | (Number << 20) | (1U << 24));
    for (Poll = 0; Poll < ANSWER_POLLS && !HasAnswer(Bus); Poll++) {
        Bus->Io->PauseUs(Bus->Io->Context, POLL_US);
    }
    if (!HasAnswer(Bus)) {
        return false;
    }
    Answer = Read(Bus, READ_FIFO);
    *Value = (uint8_t)Answer;
    return ((Answer >> 8) & 0xFU) == Bus->Command;
}

bool SwrReadChip(SWR_BUS *Bus, uint32_t Number, uint16_t Register, uint8_t *Value)
{
    uint32_t Try;

    for (Try = 0; Try < READ_TRIES; Try++) {
        if (ReadOnce(Bus, Number, Register, Value)) {
            return true;
        }
    }
    return false;
}
