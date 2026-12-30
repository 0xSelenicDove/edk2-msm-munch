/*
 * uartcore - the parts of the munchuart serial driver that touch no hardware and no Windows API,
 * so that they can be tested on any computer (test_uartcore.c).
 */
#pragma once

// Clock sources of the SE6 clock generator (GCC RCG, register value).
#define UART_CLOCK_SOURCE_XO          0U    // 19.2 MHz crystal
#define UART_CLOCK_SOURCE_GPLL0_EVEN  6U    // 300 MHz

#define UART_OVERSAMPLE               16U   // QUP hardware version 2.5 and later
#define UART_MAX_DIVIDER              0xFFFU

// Everything needed to program one baud rate.
typedef struct {
    unsigned int RcgCfg;        // RCG CFG register: source, M/N mode, pre-divider
    unsigned int RcgM;          // RCG M register
    unsigned int RcgN;          // RCG N register (already inverted)
    unsigned int RcgD;          // RCG D register (already inverted)
    unsigned int ClockHz;       // resulting serial engine clock
    unsigned int Divider;       // serial engine divider
    unsigned int ActualBaud;
} UART_CLOCK_PLAN;

// Returns 1 and fills Plan if Baud can be made within 2 %, otherwise 0.
int UartPlanClock(unsigned int Baud, UART_CLOCK_PLAN *Plan);

// Byte ring: one interrupt handler fills it, one reader empties it, under the same lock.
#define UART_RING_SIZE  16384U              // must be a power of two; 55 ms at 3 Mbaud

typedef struct {
    unsigned int  Head;                     // free-running count of bytes put in
    unsigned int  Tail;                     // free-running count of bytes taken out
    unsigned char Data[UART_RING_SIZE];
} UART_RING;

void         RingReset(UART_RING *Ring);
unsigned int RingCount(const UART_RING *Ring);
unsigned int RingSpace(const UART_RING *Ring);
int          RingPut(UART_RING *Ring, unsigned char Byte);      // 0 if full
unsigned int RingGet(UART_RING *Ring, unsigned char *Buffer, unsigned int Length);

// Pack up to 4 bytes into a transmit FIFO word, first byte in the lowest bits.
unsigned int UartPackWord(const unsigned char *Data, unsigned int Length);

// How the RTS and CTS lines are driven.
typedef enum {
    UartRtsAutomatic,           // hardware: ready while the receive FIFO has room
    UartRtsReady,               // held asserted: the chip may send
    UartRtsNotReady             // held deasserted: the chip must wait
} UART_RTS_MODE;

typedef struct {
    int           UseCts;       // the transmitter waits for CTS
    UART_RTS_MODE Rts;
} UART_FLOW;

// Decides when the traffic counters are worth a line in the log: at each new error, after a number
// of those only when the errors have doubled, and when the received bytes pass 64 KB, 256 KB, 1 MB ... so that no error lines means
// "no errors in that many bytes".
#define UART_REPORT_FIRST_BYTES   0x10000U
#define UART_REPORT_GROWTH        4U
#define UART_REPORT_MAX_ERRORS    20U

typedef struct {
    unsigned int LoggedErrors;
    unsigned int NextBytes;                 // 0: no further lines for the amount
    unsigned int ErrorLinesLeft;
} UART_REPORT;

void UartReportReset(UART_REPORT *Report);
int  UartReportDue(UART_REPORT *Report, unsigned int Errors, unsigned int Bytes);

// Translate a SERIAL_HANDFLOW.  Returns 0 if it asks for something the hardware cannot do.
int UartFlowFromHandflow(unsigned int ControlHandShake, unsigned int FlowReplace, UART_FLOW *Flow);
