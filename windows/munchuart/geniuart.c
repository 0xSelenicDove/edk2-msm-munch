/* geniuart - see geniuart.h.  Register names and sequences as in Linux qcom_geni_serial.c. */
#include "geniuart.h"

#define BIT(n)                (1UL << (n))

// Clock registers, relative to the SE6 branch register (GCC + 0x1772C).
#define GCC_BRANCH            0x00
#define GCC_RCG_CMD           0x04
#define GCC_RCG_CFG           0x08
#define GCC_RCG_M             0x0C
#define GCC_RCG_N             0x10
#define GCC_RCG_D             0x14
#define GCC_RCG_DFSR          0x18
#define BRANCH_OFF            BIT(31)
#define RCG_CMD_UPDATE        BIT(0)
#define RCG_CMD_ROOT_EN       BIT(1)
#define RCG_DFS_EN            BIT(0)

// Serial engine registers.
#define GENI_FORCE_DEFAULT    0x020
#define GENI_OUTPUT_CTRL      0x024
#define GENI_CGC_CTRL         0x028
#define GENI_STATUS           0x040
#define GENI_SER_M_CLK_CFG    0x048
#define GENI_SER_S_CLK_CFG    0x04C
#define GENI_IF_DISABLE_RO    0x064
#define GENI_FW_REVISION_RO   0x068
#define GENI_CLK_SEL          0x07C
#define UART_LOOPBACK_CFG     0x22C
#define GENI_BYTE_GRAN        0x254
#define GENI_DMA_MODE_EN      0x258
#define UART_TX_TRANS_CFG     0x25C
#define GENI_TX_PACKING_CFG0  0x260
#define GENI_TX_PACKING_CFG1  0x264
#define UART_TX_WORD_LEN      0x268
#define UART_TX_STOP_BIT_LEN  0x26C
#define UART_TX_TRANS_LEN     0x270
#define UART_RX_TRANS_CFG     0x280
#define GENI_RX_PACKING_CFG0  0x284
#define GENI_RX_PACKING_CFG1  0x288
#define UART_RX_WORD_LEN      0x28C
#define UART_RX_STALE_CNT     0x294
#define UART_TX_PARITY_CFG    0x2A4
#define UART_RX_PARITY_CFG    0x2A8
#define UART_MANUAL_RFR       0x2AC
#define GENI_M_CMD0           0x600
#define GENI_M_CMD_CTRL       0x604
#define GENI_M_IRQ_STATUS     0x610
#define GENI_M_IRQ_EN         0x614
#define GENI_M_IRQ_CLEAR      0x618
#define GENI_S_CMD0           0x630
#define GENI_S_CMD_CTRL       0x634
#define GENI_S_IRQ_STATUS     0x640
#define GENI_S_IRQ_EN         0x644
#define GENI_S_IRQ_CLEAR      0x648
#define GENI_TX_FIFO          0x700
#define GENI_RX_FIFO          0x780
#define GENI_TX_FIFO_STATUS   0x800
#define GENI_RX_FIFO_STATUS   0x804
#define GENI_RX_WATERMARK     0x810
#define GENI_RX_RFR_WATERMARK 0x814
#define GENI_IOS              0x908
#define DMA_TX_IRQ_CLR        0xC44
#define DMA_RX_IRQ_CLR        0xD44
#define GENI_GSI_EVENT_EN     0xE18
#define GENI_SE_IRQ_EN        0xE1C
#define GENI_HW_PARAM_1       0xE28
#define DMA_GENERAL_CFG       0xE30

#define UART_PROTOCOL         2
#define STATUS_M_ACTIVE       BIT(0)
#define STATUS_S_ACTIVE       BIT(12)
#define CMD_START             (1UL << 27)   // UART_START_TX and UART_START_READ alike
#define CMD_CANCEL            BIT(2)
#define CMD_ABORT             BIT(1)
#define FIFO_WORDS_MASK       0x01FFFFFFUL
#define IOS_CTS_LEVEL         BIT(1)        // pin level: low means asserted

#define TX_CTS_MASK           BIT(1)        // 1 = send without looking at CTS
#define TX_PARITY_EN          BIT(0)
#define RX_PARITY_EN          BIT(4)
#define RFR_MANUAL            BIT(31)
#define RFR_NOT_READY         BIT(1)
#define RFR_READY             BIT(0)

#define M_CMD_DONE            BIT(0)
#define S_PARITY              BIT(9)        // S_GP_IRQ_0
#define S_FRAMING             BIT(10)       // S_GP_IRQ_1
#define S_BREAK_START         BIT(11)       // S_GP_IRQ_2
#define S_BREAK_END           BIT(12)       // S_GP_IRQ_3
#define S_RX_FIFO_WR_ERR      BIT(25)
#define S_RX_WATERMARK        BIT(26)
#define S_RX_LAST             BIT(27)
#define S_ERRORS              (S_PARITY | S_FRAMING | S_BREAK_START | S_BREAK_END | S_RX_FIFO_WR_ERR)
#define S_RECEIVE             (S_RX_WATERMARK | S_RX_LAST)

// Packing vectors: start bit << 5, (length - 1) << 1, bit 0 = last one of the word.
#define PACK(StartBit, Last)  (((StartBit) << 5) | (7UL << 1) | (Last))

#define RX_STALE_BITS         160UL         // bytes below the watermark are handed over after this pause
#define RX_WATERMARK_BYTES    12UL
#define RX_RFR_MARGIN_BYTES   8UL           // room left when RTS goes away
#define RX_DEPTH_MIN          32UL

#define POLL_STEP_US          5
#define POLL_STEPS            200           // 1 ms

static ULONG Read(const GENI_UART *Uart, ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Uart->Se + Offset));
}

static void Write(const GENI_UART *Uart, ULONG Offset, ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Uart->Se + Offset), Value);
}

static ULONG GccRead(const GENI_UART *Uart, ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Uart->Gcc + Offset));
}

static void GccWrite(const GENI_UART *Uart, ULONG Offset, ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Uart->Gcc + Offset), Value);
}

static BOOLEAN WaitStatusClear(const GENI_UART *Uart, ULONG Bit)
{
    ULONG I;

    for (I = 0; I < POLL_STEPS; I++) {
        if ((Read(Uart, GENI_STATUS) & Bit) == 0) {
            return TRUE;
        }
        KeStallExecutionProcessor(POLL_STEP_US);
    }
    return FALSE;
}

// Cancel a sequencer's command, and abort it if that does not help.
static void StopSequencer(const GENI_UART *Uart, ULONG ControlRegister, ULONG ActiveBit)
{
    if ((Read(Uart, GENI_STATUS) & ActiveBit) == 0) {
        return;
    }
    Write(Uart, ControlRegister, CMD_CANCEL);
    if (!WaitStatusClear(Uart, ActiveBit)) {
        Write(Uart, ControlRegister, CMD_ABORT);
        (void)WaitStatusClear(Uart, ActiveBit);
    }
}

NTSTATUS GeniCheckEngine(const GENI_UART *Uart)
{
    // Reading the engine while its clock is off would hang the phone.
    if ((GccRead(Uart, GCC_BRANCH) & BRANCH_OFF) != 0) {
        return STATUS_DEVICE_NOT_READY;
    }
    if (((Read(Uart, GENI_FW_REVISION_RO) >> 8) & 0xFF) != UART_PROTOCOL ||
        (Read(Uart, GENI_IF_DISABLE_RO) & BIT(0)) != 0) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    return STATUS_SUCCESS;
}

void GeniInitialize(const GENI_UART *Uart)
{
    ULONG Depth;

    GeniDisableInterrupts(Uart);
    StopSequencer(Uart, GENI_M_CMD_CTRL, STATUS_M_ACTIVE);
    StopSequencer(Uart, GENI_S_CMD_CTRL, STATUS_S_ACTIVE);

    Write(Uart, GENI_GSI_EVENT_EN, 0);
    Write(Uart, GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    Write(Uart, GENI_S_IRQ_CLEAR, 0xFFFFFFFF);
    Write(Uart, DMA_TX_IRQ_CLR, 0xFFFFFFFF);
    Write(Uart, DMA_RX_IRQ_CLR, 0xFFFFFFFF);
    Write(Uart, GENI_CGC_CTRL, Read(Uart, GENI_CGC_CTRL) | 0x7F);
    Write(Uart, DMA_GENERAL_CFG, Read(Uart, DMA_GENERAL_CFG) | 0x0F);
    Write(Uart, GENI_OUTPUT_CTRL, 0x7F);
    Write(Uart, GENI_FORCE_DEFAULT, BIT(0));
    Write(Uart, GENI_SE_IRQ_EN, Read(Uart, GENI_SE_IRQ_EN) | 0x0F);
    Write(Uart, GENI_DMA_MODE_EN, Read(Uart, GENI_DMA_MODE_EN) & ~BIT(0));

    // Transmit: four bytes per FIFO word.  Receive: one.
    Write(Uart, GENI_TX_PACKING_CFG0, PACK(0UL, 0) | (PACK(8UL, 0) << 10));
    Write(Uart, GENI_TX_PACKING_CFG1, PACK(16UL, 0) | (PACK(24UL, 1) << 10));
    Write(Uart, GENI_RX_PACKING_CFG0, PACK(0UL, 1));
    Write(Uart, GENI_RX_PACKING_CFG1, 0);
    Write(Uart, GENI_BYTE_GRAN, 0);

    Depth = (Read(Uart, GENI_HW_PARAM_1) >> 16) & 0x3F;
    if (Depth < RX_DEPTH_MIN) {
        Depth = RX_DEPTH_MIN;
    }
    Write(Uart, GENI_RX_WATERMARK, RX_WATERMARK_BYTES);
    Write(Uart, GENI_RX_RFR_WATERMARK, Depth - RX_RFR_MARGIN_BYTES);

    // 8 data bits, no parity, 1 stop bit: all that an H4 Bluetooth chip uses.
    Write(Uart, UART_LOOPBACK_CFG, 0);
    Write(Uart, UART_TX_TRANS_CFG, Read(Uart, UART_TX_TRANS_CFG) & ~TX_PARITY_EN);
    Write(Uart, UART_TX_PARITY_CFG, 0);
    Write(Uart, UART_RX_TRANS_CFG, Read(Uart, UART_RX_TRANS_CFG) & ~RX_PARITY_EN);
    Write(Uart, UART_RX_PARITY_CFG, 0);
    Write(Uart, UART_TX_WORD_LEN, 8);
    Write(Uart, UART_RX_WORD_LEN, 8);
    Write(Uart, UART_TX_STOP_BIT_LEN, 0);
    Write(Uart, UART_RX_STALE_CNT, RX_STALE_BITS);
}

// The receiver must be stopped and nothing may be on its way out.
BOOLEAN GeniSetClock(const GENI_UART *Uart, const UART_CLOCK_PLAN *Plan)
{
    ULONG I;

    GccWrite(Uart, GCC_RCG_DFSR, GccRead(Uart, GCC_RCG_DFSR) & ~RCG_DFS_EN);
    GccWrite(Uart, GCC_RCG_M, Plan->RcgM);
    GccWrite(Uart, GCC_RCG_N, Plan->RcgN);
    GccWrite(Uart, GCC_RCG_D, Plan->RcgD);
    GccWrite(Uart, GCC_RCG_CFG, Plan->RcgCfg);
    GccWrite(Uart, GCC_RCG_CMD, GccRead(Uart, GCC_RCG_CMD) | RCG_CMD_ROOT_EN);
    GccWrite(Uart, GCC_RCG_CMD, GccRead(Uart, GCC_RCG_CMD) | RCG_CMD_UPDATE);
    for (I = 0; (GccRead(Uart, GCC_RCG_CMD) & RCG_CMD_UPDATE) != 0; I++) {
        if (I >= POLL_STEPS) {
            return FALSE;
        }
        KeStallExecutionProcessor(POLL_STEP_US);
    }

    Write(Uart, GENI_CLK_SEL, 0);
    Write(Uart, GENI_SER_M_CLK_CFG, (Plan->Divider << 4) | BIT(0));
    Write(Uart, GENI_SER_S_CLK_CFG, (Plan->Divider << 4) | BIT(0));
    return TRUE;
}

void GeniSetFlow(const GENI_UART *Uart, const UART_FLOW *Flow)
{
    ULONG Config = Read(Uart, UART_TX_TRANS_CFG);
    ULONG Rfr;

    Write(Uart, UART_TX_TRANS_CFG, Flow->UseCts ? (Config & ~TX_CTS_MASK) : (Config | TX_CTS_MASK));

    switch (Flow->Rts) {
    case UartRtsReady:
        Rfr = RFR_MANUAL | RFR_READY;
        break;
    case UartRtsNotReady:
        Rfr = RFR_MANUAL | RFR_NOT_READY;
        break;
    default:
        Rfr = 0;
        break;
    }
    Write(Uart, UART_MANUAL_RFR, Rfr);
}

BOOLEAN GeniCtsAsserted(const GENI_UART *Uart)
{
    return (Read(Uart, GENI_IOS) & IOS_CTS_LEVEL) == 0;
}

void GeniStartReceive(const GENI_UART *Uart)
{
    Write(Uart, GENI_S_CMD0, CMD_START);
}

void GeniStopReceive(const GENI_UART *Uart)
{
    StopSequencer(Uart, GENI_S_CMD_CTRL, STATUS_S_ACTIVE);
}

// Move received bytes to the ring.  Bytes that find no room stay in the FIFO.
ULONG GeniDrainReceive(const GENI_UART *Uart, UART_RING *Ring)
{
    ULONG Total = 0;
    ULONG Words;
    ULONG Space;
    ULONG I;

    for (;;) {
        Words = Read(Uart, GENI_RX_FIFO_STATUS) & FIFO_WORDS_MASK;
        Space = RingSpace(Ring);
        if (Words > Space) {
            Words = Space;
        }
        if (Words == 0) {
            return Total;
        }
        for (I = 0; I < Words; I++) {
            (void)RingPut(Ring, (UCHAR)Read(Uart, GENI_RX_FIFO));
        }
        Total += Words;
    }
}

void GeniDiscardReceive(const GENI_UART *Uart)
{
    ULONG I;

    for (I = 0; I < 4 * RX_DEPTH_MIN && (Read(Uart, GENI_RX_FIFO_STATUS) & FIFO_WORDS_MASK) != 0; I++) {
        (void)Read(Uart, GENI_RX_FIFO);
    }
}

// Length must be 1 to GENI_TX_CHUNK_BYTES, and no transmission may be active.
void GeniStartTransmit(const GENI_UART *Uart, const UCHAR *Data, ULONG Length)
{
    ULONG I;

    Write(Uart, GENI_M_IRQ_CLEAR, M_CMD_DONE);
    Write(Uart, UART_TX_TRANS_LEN, Length);
    Write(Uart, GENI_M_CMD0, CMD_START);
    for (I = 0; I < Length; I += 4) {
        Write(Uart, GENI_TX_FIFO, UartPackWord(Data + I, Length - I));
    }
}

// Returns about how many bytes were still in the FIFO.
ULONG GeniCancelTransmit(const GENI_UART *Uart)
{
    ULONG Left = (Read(Uart, GENI_TX_FIFO_STATUS) & FIFO_WORDS_MASK) * 4;

    StopSequencer(Uart, GENI_M_CMD_CTRL, STATUS_M_ACTIVE);
    Write(Uart, GENI_M_IRQ_CLEAR, 0xFFFFFFFF);
    return Left;
}

void GeniEnableInterrupts(const GENI_UART *Uart, BOOLEAN Receive)
{
    Write(Uart, GENI_M_IRQ_EN, M_CMD_DONE);
    Write(Uart, GENI_S_IRQ_EN, S_ERRORS | (Receive ? S_RECEIVE : 0));
}

void GeniDisableInterrupts(const GENI_UART *Uart)
{
    Write(Uart, GENI_M_IRQ_EN, 0);
    Write(Uart, GENI_S_IRQ_EN, 0);
}

GENI_EVENTS GeniTakeEvents(const GENI_UART *Uart)
{
    GENI_EVENTS Events = { 0 };
    ULONG       Main = Read(Uart, GENI_M_IRQ_STATUS) & Read(Uart, GENI_M_IRQ_EN);
    ULONG       Secondary = Read(Uart, GENI_S_IRQ_STATUS) & Read(Uart, GENI_S_IRQ_EN);

    if (Main != 0) {
        Write(Uart, GENI_M_IRQ_CLEAR, Main);
    }
    if (Secondary != 0) {
        Write(Uart, GENI_S_IRQ_CLEAR, Secondary);
    }
    Events.Ours = (Main | Secondary) != 0;
    Events.Receive = (Secondary & S_RECEIVE) != 0;
    Events.TransmitDone = (Main & M_CMD_DONE) != 0;
    Events.Break = (Secondary & S_BREAK_START) != 0;
    Events.Overrun = (Secondary & S_RX_FIFO_WR_ERR) != 0;
    Events.ParityOrFraming = (Secondary & (S_PARITY | S_FRAMING)) != 0;
    return Events;
}
