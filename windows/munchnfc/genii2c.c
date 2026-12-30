/* genii2c - see genii2c.h */
#include "genii2c.h"

#define GENI_FORCE_DEFAULT    0x020U
#define GENI_OUTPUT_CTRL      0x024U
#define GENI_CGC_CTRL         0x028U
#define GENI_STATUS           0x040U
#define GENI_SER_M_CLK_CFG    0x048U
#define GENI_IF_DISABLE_RO    0x064U
#define GENI_FW_REVISION_RO   0x068U
#define GENI_CLK_SEL          0x07CU
#define GENI_BYTE_GRAN        0x254U
#define GENI_DMA_MODE_EN      0x258U
#define GENI_TX_PACKING_CFG0  0x260U
#define GENI_TX_PACKING_CFG1  0x264U
#define I2C_TX_TRANS_LEN      0x26CU
#define I2C_RX_TRANS_LEN      0x270U
#define I2C_SCL_COUNTERS      0x278U
#define GENI_RX_PACKING_CFG0  0x284U
#define GENI_RX_PACKING_CFG1  0x288U
#define GENI_M_CMD0           0x600U
#define GENI_M_CMD_CTRL       0x604U
#define GENI_M_IRQ_STATUS     0x610U
#define GENI_M_IRQ_EN         0x614U
#define GENI_M_IRQ_CLEAR      0x618U
#define GENI_TX_FIFO          0x700U
#define GENI_RX_FIFO          0x780U
#define GENI_TX_FIFO_STATUS   0x800U
#define GENI_RX_FIFO_STATUS   0x804U
#define GENI_SE_GSI_EVENT_EN  0xE18U
#define GENI_SE_IRQ_EN        0xE1CU
#define DMA_GENERAL_CFG       0xE30U
#define GENI_HW_PARAM_0       0xE24U

#define STATUS_M_ACTIVE       0x1U
#define PROTOCOL_I2C          3U
#define TX_FIFO_WORDS_MASK    0x0FFFFFFFU
#define RX_FIFO_WORDS_MASK    0x01FFFFFFU
#define TX_DEPTH(Param)       (((Param) >> 16) & 0x3FU)
#define TX_DEPTH_FALLBACK     8U
#define M_CMD_ABORT           0x2U
#define CMD_WRITE             (1U << 27)
#define CMD_READ              (2U << 27)
#define ADDRESS_SHIFT         9
#define IRQ_ALL               0xFFFFFFFFU

#define IRQ_DONE              (1U << 0)
#define IRQ_NACK              (1U << 10)
// overrun, illegal command, command failure, no answer, bus error, arbitration lost
#define IRQ_ERRORS            ((1U << 1) | (1U << 2) | (1U << 3) | IRQ_NACK | (1U << 12) | (1U << 13))

// 19.2 MHz / 7; high 10, low 11, cycle 26: 100 kHz
#define CLOCK_CONFIG          ((7U << 4) | 1U)
#define SCL_COUNTERS          ((10U << 20) | (11U << 10) | 26U)
// Four bytes per FIFO word, first byte lowest, most significant bit first.
#define PACKING_CFG0          0x0007F8FEU
#define PACKING_CFG1          0x000FFEFEU

#define POLL_US               20U
#define TIMEOUT_BASE_US       100000U
#define TIMEOUT_BYTE_US       500U          // a byte takes 90 us; the chip may stretch the clock
#define ABORT_WAIT_US         2000U
#define STALE_WORDS_MAX       64U           // more than the FIFO holds
#define WRITE_TRIES           5U
#define WRITE_RETRY_US        5000U

static uint32_t Rd(const I2C_BUS *Bus, uint32_t Offset)
{
    return Bus->Ops.Read(Bus->Ops.Context, Offset);
}

static void Wr(const I2C_BUS *Bus, uint32_t Offset, uint32_t Value)
{
    Bus->Ops.Write(Bus->Ops.Context, Offset, Value);
}

static void Pause(const I2C_BUS *Bus, uint32_t Us)
{
    Bus->Ops.PauseUs(Bus->Ops.Context, Us);
}

static void StopCommand(const I2C_BUS *Bus)
{
    if ((Rd(Bus, GENI_STATUS) & STATUS_M_ACTIVE) != 0) {
        Wr(Bus, GENI_M_CMD_CTRL, M_CMD_ABORT);
        Pause(Bus, ABORT_WAIT_US);
    }
    Wr(Bus, GENI_M_IRQ_CLEAR, IRQ_ALL);
}

I2C_RESULT I2cInit(I2C_BUS *Bus, const I2C_OPS *Ops, uint8_t Address)
{
    Bus->Ops        = *Ops;
    Bus->Address    = Address;
    Bus->LastIrq    = 0;
    Bus->LastStatus = 0;

    if (((Rd(Bus, GENI_FW_REVISION_RO) >> 8) & 0xFFU) != PROTOCOL_I2C) {
        return I2C_WRONG_FIRMWARE;
    }
    if ((Rd(Bus, GENI_IF_DISABLE_RO) & 1U) != 0) {
        return I2C_FIFO_DISABLED;
    }
    Bus->TxDepth = TX_DEPTH(Rd(Bus, GENI_HW_PARAM_0));
    if (Bus->TxDepth == 0) {
        Bus->TxDepth = TX_DEPTH_FALLBACK;
    }

    // No DMA.  Everything is polled; the interrupt enables match the sequence proven by the firmware.
    Wr(Bus, GENI_SE_GSI_EVENT_EN, 0);
    Wr(Bus, GENI_SE_IRQ_EN, Rd(Bus, GENI_SE_IRQ_EN) | 0xFU);
    Wr(Bus, GENI_M_IRQ_EN, Rd(Bus, GENI_M_IRQ_EN) | 0x7FU);
    Wr(Bus, GENI_CGC_CTRL, Rd(Bus, GENI_CGC_CTRL) | 0x7FU);
    Wr(Bus, DMA_GENERAL_CFG, Rd(Bus, DMA_GENERAL_CFG) | 0xFU);
    Wr(Bus, GENI_OUTPUT_CTRL, 0x7FU);
    Wr(Bus, GENI_FORCE_DEFAULT, 1U);
    Wr(Bus, GENI_DMA_MODE_EN, Rd(Bus, GENI_DMA_MODE_EN) & ~1U);
    Wr(Bus, GENI_TX_PACKING_CFG0, PACKING_CFG0);
    Wr(Bus, GENI_TX_PACKING_CFG1, PACKING_CFG1);
    Wr(Bus, GENI_RX_PACKING_CFG0, PACKING_CFG0);
    Wr(Bus, GENI_RX_PACKING_CFG1, PACKING_CFG1);
    Wr(Bus, GENI_BYTE_GRAN, 0);
    Wr(Bus, GENI_CLK_SEL, 0);
    Wr(Bus, GENI_SER_M_CLK_CFG, CLOCK_CONFIG);
    Wr(Bus, I2C_SCL_COUNTERS, SCL_COUNTERS);
    StopCommand(Bus);
    return I2C_OK;
}

static size_t FillFifo(const I2C_BUS *Bus, const uint8_t *Data, size_t Length, size_t Sent)
{
    uint32_t Used = Rd(Bus, GENI_TX_FIFO_STATUS) & TX_FIFO_WORDS_MASK;
    uint32_t Word;
    unsigned Byte;

    for (; (Used < Bus->TxDepth) && (Sent < Length); Used++) {
        Word = 0;
        for (Byte = 0; (Byte < 4) && (Sent < Length); Byte++) {
            Word |= (uint32_t)Data[Sent++] << (8 * Byte);
        }
        Wr(Bus, GENI_TX_FIFO, Word);
    }
    return Sent;
}

static size_t DrainFifo(const I2C_BUS *Bus, uint8_t *Data, size_t Length, size_t Got)
{
    uint32_t Words = Rd(Bus, GENI_RX_FIFO_STATUS) & RX_FIFO_WORDS_MASK;
    uint32_t Word;
    unsigned Byte;

    for (; Words > 0; Words--) {
        Word = Rd(Bus, GENI_RX_FIFO);
        for (Byte = 0; (Byte < 4) && (Got < Length); Byte++) {
            Data[Got++] = (uint8_t)(Word >> (8 * Byte));
        }
    }
    return Got;
}

/* Drop what a failed command left behind, or the next read would take it for its answer. */
static void DiscardFifo(const I2C_BUS *Bus)
{
    unsigned Word;

    for (Word = 0; (Word < STALE_WORDS_MAX) && ((Rd(Bus, GENI_RX_FIFO_STATUS) & RX_FIFO_WORDS_MASK) != 0); Word++) {
        (void)Rd(Bus, GENI_RX_FIFO);
    }
}

/* Run one command.  Exactly one of Out (write) and In (read) is given. */
static I2C_RESULT Transfer(I2C_BUS *Bus, const uint8_t *Out, uint8_t *In, size_t Length)
{
    uint64_t Deadline;
    uint32_t Irq;
    size_t   Moved = 0;
    int      Late;

    if ((Length == 0) || (Length > NCI_MAX_PACKET)) {
        return I2C_BAD_LENGTH;
    }

    DiscardFifo(Bus);
    Wr(Bus, GENI_M_IRQ_CLEAR, IRQ_ALL);
    Wr(Bus, (Out != NULL) ? I2C_TX_TRANS_LEN : I2C_RX_TRANS_LEN, (uint32_t)Length);
    Wr(Bus, GENI_M_CMD0, ((Out != NULL) ? CMD_WRITE : CMD_READ) | ((uint32_t)Bus->Address << ADDRESS_SHIFT));

    Deadline = Bus->Ops.NowUs(Bus->Ops.Context) + TIMEOUT_BASE_US + (uint64_t)Length * TIMEOUT_BYTE_US;
    for (;;) {
        // Clock before status: if this thread was held up, a finished command still counts.
        // Status before the FIFO: once it says "done", everything received is already there.
        Late = Bus->Ops.NowUs(Bus->Ops.Context) >= Deadline;
        Irq  = Rd(Bus, GENI_M_IRQ_STATUS);
        if (In != NULL) {
            Moved = DrainFifo(Bus, In, Length, Moved);
        }
        if (((Irq & (IRQ_ERRORS | IRQ_DONE)) != 0) || Late) {
            break;
        }
        if (Out != NULL) {
            Moved = FillFifo(Bus, Out, Length, Moved);
        }
        Pause(Bus, POLL_US);
    }

    if (((Irq & IRQ_ERRORS) == 0) && ((Irq & IRQ_DONE) != 0) && (Moved == Length)) {
        return I2C_OK;
    }
    Bus->LastIrq    = Irq;
    Bus->LastStatus = Rd(Bus, GENI_STATUS);
    StopCommand(Bus);
    if ((Irq & IRQ_NACK) != 0) {
        return I2C_NO_ANSWER;
    }
    return ((Irq & (IRQ_ERRORS | IRQ_DONE)) != 0) ? I2C_BUS_ERROR : I2C_TIMEOUT;
}

I2C_RESULT I2cWrite(I2C_BUS *Bus, const uint8_t *Data, size_t Length)
{
    return Transfer(Bus, Data, NULL, Length);
}

I2C_RESULT I2cRead(I2C_BUS *Bus, uint8_t *Data, size_t Length)
{
    return Transfer(Bus, NULL, Data, Length);
}

I2C_RESULT NciWritePacket(I2C_BUS *Bus, const uint8_t *Packet, size_t Length)
{
    I2C_RESULT Result = I2C_BAD_LENGTH;
    unsigned   Try;

    if ((Length < NCI_HEADER_LEN) || (Length != NCI_HEADER_LEN + (size_t)Packet[2])) {
        return I2C_BAD_LENGTH;
    }
    for (Try = 0; Try < WRITE_TRIES; Try++) {
        if (Try > 0) {
            Pause(Bus, WRITE_RETRY_US);
        }
        Result = I2cWrite(Bus, Packet, Length);
        if (Result != I2C_NO_ANSWER) {
            break;
        }
    }
    return Result;
}

I2C_RESULT NciReadPacket(I2C_BUS *Bus, uint8_t Packet[NCI_MAX_PACKET], size_t *Length)
{
    I2C_RESULT Result;

    *Length = 0;
    Result = I2cRead(Bus, Packet, NCI_HEADER_LEN);
    if (Result != I2C_OK) {
        return Result;
    }
    // An idle bus reads as ones; no NCI packet starts that way.
    if ((Packet[0] == 0xFF) && (Packet[1] == 0xFF)) {
        return I2C_BAD_PACKET;
    }
    if (Packet[2] != 0) {
        Result = I2cRead(Bus, &Packet[NCI_HEADER_LEN], Packet[2]);
        if (Result != I2C_OK) {
            return Result;
        }
    }
    *Length = NCI_HEADER_LEN + (size_t)Packet[2];
    return I2C_OK;
}

const char *I2cResultText(I2C_RESULT Result)
{
    switch (Result) {
    case I2C_OK:             return "ok";
    case I2C_NO_ANSWER:      return "no answer";
    case I2C_BUS_ERROR:      return "bus error";
    case I2C_TIMEOUT:        return "timeout";
    case I2C_BAD_LENGTH:     return "bad length";
    case I2C_BAD_PACKET:     return "not an NCI packet";
    case I2C_WRONG_FIRMWARE: return "engine has no I2C firmware";
    case I2C_FIFO_DISABLED:  return "engine FIFO disabled";
    default:                 return "?";
    }
}
