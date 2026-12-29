/*
 * geniuart - register access for the QUP serial engine 6 as a UART (GENI, FIFO mode).
 *
 * The same sequence as MunchBtDxe, which has talked to the Bluetooth chip on the phone, with two
 * differences: interrupts, and one received byte per FIFO word.  With four bytes per word the
 * hardware reports only for the newest word how many bytes in it are valid, so a short word in the
 * middle (two packets with a small pause between them) could not be told from a full one.
 *
 * No locking here.  Callers hold the interrupt lock.
 */
#pragma once

#include <ntddk.h>
#include "uartcore.h"

#define GENI_TX_CHUNK_BYTES  64U            // transmit FIFO: 16 words of 4 bytes

typedef struct {
    volatile UCHAR *Se;                     // serial engine registers
    volatile UCHAR *Gcc;                    // clock branch and generator, from the branch register on
} GENI_UART;

// What an interrupt was about.
typedef struct {
    BOOLEAN Ours;
    BOOLEAN Receive;
    BOOLEAN TransmitDone;
    BOOLEAN Break;
    BOOLEAN Overrun;
    BOOLEAN ParityOrFraming;
} GENI_EVENTS;

NTSTATUS    GeniCheckEngine(const GENI_UART *Uart);
void        GeniInitialize(const GENI_UART *Uart);
BOOLEAN     GeniSetClock(const GENI_UART *Uart, const UART_CLOCK_PLAN *Plan);
void        GeniSetFlow(const GENI_UART *Uart, const UART_FLOW *Flow);
BOOLEAN     GeniCtsAsserted(const GENI_UART *Uart);

void        GeniStartReceive(const GENI_UART *Uart);
void        GeniStopReceive(const GENI_UART *Uart);
ULONG       GeniDrainReceive(const GENI_UART *Uart, UART_RING *Ring);
void        GeniDiscardReceive(const GENI_UART *Uart);

void        GeniStartTransmit(const GENI_UART *Uart, const UCHAR *Data, ULONG Length);
ULONG       GeniCancelTransmit(const GENI_UART *Uart);

void        GeniEnableInterrupts(const GENI_UART *Uart, BOOLEAN Receive);
void        GeniDisableInterrupts(const GENI_UART *Uart);
GENI_EVENTS GeniTakeEvents(const GENI_UART *Uart);
