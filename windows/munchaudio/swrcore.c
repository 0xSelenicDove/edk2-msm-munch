/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* swrcore - see swrcore.h.  Registers and order of the steps: Linux drivers/soundwire/qcom.c */
#include "swrcore.h"

#define VERSION           0x0000U
#define VERSION_1_5_1     0x01050001U
#define CONFIG            0x0004U
#define CONFIG_ON         3U                    // enable, interrupts as pulses
#define INTERRUPT_CLEAR   0x0208U
#define WRITE_COMMAND     0x0300U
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
#define SWITCH_POLLS      100U
#define BROADCAST         0xFU                  // command number and chip number
#define BUS_STATUS        0x104CU               // bit 0: the bank in use
#define MIC_CHANNEL       1U
#define SAMPLE_INTERVAL   1U                    // counted from 0
#define OFFSET            1U
#define WHOLE_ROW         0xF1U                 // columns 1 to 15

// Settings exist twice.  The unused bank is filled, then a broadcast makes the whole bus change over at once.
#define BANK_FRAME(Bank)       (FRAME + 0x40U * (Bank))
#define PORT2_WORD             0x122CU
#define PORT2_CONTROL(Bank)    (0x1224U + 0x40U * (Bank))
#define PORT2_LANE(Bank)       (0x1228U + 0x40U * (Bank))
#define PORT2_COLUMNS(Bank)    (0x1234U + 0x40U * (Bank))
#define CHIP_FRAME(Bank)       (uint16_t)(0x0060U + 0x10U * (Bank))
#define CHIP_CLOCK_HALF(Bank)  (uint16_t)(0x00E0U + 0x10U * (Bank))
#define CHIP_PORT1(Bank, Item) (uint16_t)(0x0120U + 0x10U * (Bank) + (Item))
#define ITEM_CHANNELS          0U
#define ITEM_INTERVAL          2U
#define ITEM_OFFSET            4U
#define ITEM_OFFSET2           5U
#define ITEM_LANE              8U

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

static bool WaitForWrites(const SWR_BUS *Bus)
{
    uint32_t Poll;

    for (Poll = 0; Poll < ANSWER_POLLS; Poll++) {
        if (((Read(Bus, FIFO_STATUS) >> 8) & 0x1FU) == 0) {
            return true;
        }
        Bus->Io->PauseUs(Bus->Io->Context, POLL_US);
    }
    return false;
}

bool SwrWriteChip(SWR_BUS *Bus, uint32_t Number, uint16_t Register, uint8_t Value)
{
    if (!WaitForWrites(Bus)) {
        return false;
    }
    Bus->Command = Bus->Command % LAST_COMMAND + 1U;
    Write(Bus, WRITE_COMMAND, Register | (Bus->Command << 16) | (Number << 20) | ((uint32_t)Value << 24));
    return WaitForWrites(Bus);
}

static bool FillBank(SWR_BUS *Bus, uint32_t Number, uint32_t Bank, uint8_t Channels)
{
    Write(Bus, BANK_FRAME(Bank), FRAME_50_BY_16);
    Write(Bus, PORT2_LANE(Bank), 0);
    Write(Bus, PORT2_COLUMNS(Bank), WHOLE_ROW);
    Write(Bus, PORT2_CONTROL(Bank), ((uint32_t)Channels << 24) | (OFFSET << 8) | SAMPLE_INTERVAL);
    return SwrWriteChip(Bus, Number, CHIP_CLOCK_HALF(Bank), 1U) &&
           SwrWriteChip(Bus, Number, CHIP_PORT1(Bank, ITEM_INTERVAL), SAMPLE_INTERVAL) &&
           SwrWriteChip(Bus, Number, CHIP_PORT1(Bank, ITEM_OFFSET), OFFSET) &&
           SwrWriteChip(Bus, Number, CHIP_PORT1(Bank, ITEM_OFFSET2), 0) &&
           SwrWriteChip(Bus, Number, CHIP_PORT1(Bank, ITEM_LANE), 0) &&
           SwrWriteChip(Bus, Number, CHIP_PORT1(Bank, ITEM_CHANNELS), Channels);
}

static bool SwitchBank(SWR_BUS *Bus, uint32_t Bank)
{
    uint32_t Poll;

    if (!WaitForWrites(Bus)) {
        return false;
    }
    Write(Bus, INTERRUPT_CLEAR, UINT32_MAX);
    Write(Bus, WRITE_COMMAND, CHIP_FRAME(Bank) | (BROADCAST << 16) | (BROADCAST << 20) | (FRAME_50_BY_16 << 24));
    for (Poll = 0; Poll < SWITCH_POLLS; Poll++) {
        if ((Read(Bus, BUS_STATUS) & 1U) == Bank) {
            return true;
        }
        Bus->Io->PauseUs(Bus->Io->Context, POLL_US);
    }
    return false;
}

bool SwrConnectMic(SWR_BUS *Bus, uint32_t Number)
{
    Write(Bus, PORT2_WORD, 0);                  // samples of one bit
    return FillBank(Bus, Number, 1U, 0) && SwitchBank(Bus, 1U) && FillBank(Bus, Number, 0, MIC_CHANNEL) &&
           SwitchBank(Bus, 0);
}
