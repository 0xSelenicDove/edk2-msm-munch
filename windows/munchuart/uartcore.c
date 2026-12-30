/* uartcore - see uartcore.h */
#include "uartcore.h"

#define XO_HZ                 19200000U
#define GPLL0_EVEN_HZ         300000000U
#define RCG_MODE_DUAL_EDGE    (2U << 12)
#define RCG_SOURCE_SHIFT      8
#define RCG_MND_MASK          0xFFFFU
#define MAX_ERROR_PERMILLE    20U

// SERIAL_HANDFLOW bits (ntddser.h), repeated here because the tests have no Windows headers.
#define HANDFLOW_DTR_MASK       0x03U
#define HANDFLOW_CTS_HANDSHAKE  0x08U
#define HANDFLOW_DSR_ANY        0x70U       // DSR/DCD handshake, DSR sensitivity
#define HANDFLOW_XON_XOFF       0x03U       // auto transmit, auto receive
#define HANDFLOW_RTS_MASK       0xC0U
#define HANDFLOW_RTS_CONTROL    0x40U
#define HANDFLOW_RTS_HANDSHAKE  0x80U

typedef struct {
    unsigned int Source;
    unsigned int PreDivider;                // RCG register value (2 * divider - 1; 0 also means 1)
    unsigned int M;
    unsigned int N;
    unsigned int Hz;
} CLOCK_ENTRY;

// Lowest clock first.  The first line is what MunchBtDxe has proven on the phone; the others are
// from Linux (gcc-sm8250.c, ftbl_gcc_qupv3_wrap0_s0_clk_src).
static const CLOCK_ENTRY Clocks[] = {
    { UART_CLOCK_SOURCE_XO,         0,   48,   125,  7372800 },     // 9600 ... 460800
    { UART_CLOCK_SOURCE_GPLL0_EVEN, 1,  768, 15625, 14745600 },     // 921600
    { UART_CLOCK_SOURCE_GPLL0_EVEN, 1, 1536, 15625, 29491200 },     // 1843200
    { UART_CLOCK_SOURCE_GPLL0_EVEN, 1,    8,    75, 32000000 },     // 1000000, 2000000
    { UART_CLOCK_SOURCE_GPLL0_EVEN, 1,    4,    25, 48000000 },     // 3000000
    { UART_CLOCK_SOURCE_GPLL0_EVEN, 1,   16,    75, 64000000 },     // 4000000
};

static unsigned int Difference(unsigned int A, unsigned int B)
{
    return (A > B) ? A - B : B - A;
}

int UartPlanClock(unsigned int Baud, UART_CLOCK_PLAN *Plan)
{
    const CLOCK_ENTRY *Best = 0;
    unsigned int       BestDivider = 0;
    unsigned int       BestError = 0;
    unsigned int       I;

    if (Baud == 0) {
        return 0;
    }
    for (I = 0; I < sizeof(Clocks) / sizeof(Clocks[0]); I++) {
        unsigned int Units = Clocks[I].Hz / UART_OVERSAMPLE;
        unsigned int Divider = (Units + Baud / 2) / Baud;
        unsigned int Error;

        if (Divider == 0 || Divider > UART_MAX_DIVIDER) {
            continue;
        }
        Error = Difference(Units / Divider, Baud);
        if (Best == 0 || Error < BestError) {
            Best = &Clocks[I];
            BestDivider = Divider;
            BestError = Error;
        }
    }
    if (Best == 0 || BestError > Baud / 1000U * MAX_ERROR_PERMILLE + MAX_ERROR_PERMILLE) {
        return 0;
    }

    Plan->RcgCfg = RCG_MODE_DUAL_EDGE | (Best->Source << RCG_SOURCE_SHIFT) | Best->PreDivider;
    Plan->RcgM = Best->M;
    Plan->RcgN = ~(Best->N - Best->M) & RCG_MND_MASK;
    Plan->RcgD = ~Best->N & RCG_MND_MASK;
    Plan->ClockHz = Best->Hz;
    Plan->Divider = BestDivider;
    Plan->ActualBaud = Best->Hz / UART_OVERSAMPLE / BestDivider;
    return 1;
}

void RingReset(UART_RING *Ring)
{
    Ring->Head = 0;
    Ring->Tail = 0;
}

unsigned int RingCount(const UART_RING *Ring)
{
    return Ring->Head - Ring->Tail;
}

unsigned int RingSpace(const UART_RING *Ring)
{
    return UART_RING_SIZE - RingCount(Ring);
}

int RingPut(UART_RING *Ring, unsigned char Byte)
{
    if (RingSpace(Ring) == 0) {
        return 0;
    }
    Ring->Data[Ring->Head % UART_RING_SIZE] = Byte;
    Ring->Head++;
    return 1;
}

unsigned int RingGet(UART_RING *Ring, unsigned char *Buffer, unsigned int Length)
{
    unsigned int Count = RingCount(Ring);
    unsigned int I;

    if (Length > Count) {
        Length = Count;
    }
    for (I = 0; I < Length; I++) {
        Buffer[I] = Ring->Data[(Ring->Tail + I) % UART_RING_SIZE];
    }
    Ring->Tail += Length;
    return Length;
}

unsigned int UartPackWord(const unsigned char *Data, unsigned int Length)
{
    unsigned int Word = 0;
    unsigned int I;

    for (I = 0; I < Length && I < 4; I++) {
        Word |= (unsigned int)Data[I] << (8 * I);
    }
    return Word;
}

void UartReportReset(UART_REPORT *Report)
{
    Report->LoggedErrors = 0;
    Report->NextBytes = UART_REPORT_FIRST_BYTES;
    Report->ErrorLinesLeft = UART_REPORT_MAX_ERRORS;
}

int UartReportDue(UART_REPORT *Report, unsigned int Errors, unsigned int Bytes)
{
    int Due = 0;

    if (Errors != Report->LoggedErrors && (Report->ErrorLinesLeft != 0 || Errors / 2 >= Report->LoggedErrors)) {
        Report->LoggedErrors = Errors;
        if (Report->ErrorLinesLeft != 0) {
            Report->ErrorLinesLeft--;
        }
        Due = 1;
    }
    while (Report->NextBytes != 0 && Bytes >= Report->NextBytes) {
        Report->NextBytes = (Report->NextBytes > 0xFFFFFFFFU / UART_REPORT_GROWTH)
                                ? 0 : Report->NextBytes * UART_REPORT_GROWTH;
        Due = 1;
    }
    return Due;
}

// DTR has no wire here, so a request for it is accepted and has no effect.  The Xon/Xoff limits are
// not looked at: the Bluetooth driver fills them in although it uses RTS/CTS only.
int UartFlowFromHandflow(unsigned int ControlHandShake, unsigned int FlowReplace, UART_FLOW *Flow)
{
    if ((ControlHandShake & HANDFLOW_DSR_ANY) != 0 || (FlowReplace & HANDFLOW_XON_XOFF) != 0 ||
        (ControlHandShake & HANDFLOW_DTR_MASK) == HANDFLOW_DTR_MASK) {
        return 0;
    }
    switch (FlowReplace & HANDFLOW_RTS_MASK) {
    case HANDFLOW_RTS_HANDSHAKE:
        Flow->Rts = UartRtsAutomatic;
        break;
    case HANDFLOW_RTS_CONTROL:
        Flow->Rts = UartRtsReady;
        break;
    case 0:
        Flow->Rts = UartRtsNotReady;
        break;
    default:                                // "transmit toggle", for RS-485 converters
        return 0;
    }
    Flow->UseCts = (ControlHandShake & HANDFLOW_CTS_HANDSHAKE) != 0;
    return 1;
}
