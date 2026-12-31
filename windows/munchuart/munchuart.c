/*
 * munchuart - Windows serial port driver for the Bluetooth UART of Xiaomi munch (POCO F4).
 *
 * The platform has no PEP, so Qualcomm's UART driver, which asks the PEP for its clocks and pins,
 * cannot be used.  The firmware (MunchBtDxe) leaves the clocks running, the pins muxed and the
 * Bluetooth chip powered.  This driver runs the serial engine (QUP0 SE6) and plugs into SerCx2,
 * Windows' serial framework, which does the queues, timeouts and the resource hub connection.
 * The structure follows Microsoft's SerCx2 sample for the PL011 (ms-iot/rpi-iotcore, MIT licence).
 *
 * Call audio also comes through here, see hcicore.h.
 *
 * ACPI resources (AcpiTables/munch/bluetooth.asl):
 *   memory 0: SE6 registers             (0x00998000, 0x4000)
 *   memory 1: SE6 clock registers in GCC (0x0011772C, 0x1C)
 *   interrupt: the serial engine's, level, active high
 */

#include <ntddk.h>
#include <wdf.h>
#include <ntddser.h>
#define RESHUB_USE_HELPER_ROUTINES
#include <reshub.h>
#include <SerCx.h>

#include "filelog.h"
#include "geniuart.h"
#include "hcicore.h"
#include "munchvoice.h"
#include "uartcore.h"

#define DEFAULT_BAUD          115200UL
#define SE_LENGTH             0x4000UL
#define GCC_LENGTH            0x1CUL
#define MEMORY_RESOURCES      2

// Private requests of Qualcomm's Bluetooth driver to Qualcomm's UART driver.  SerCx2 would refuse
// them.  Here the clocks always run, so there is nothing to do.
#define IOCTL_QCOM_UART_PRIVATE    CTL_CODE(FILE_DEVICE_SERIAL_PORT, 50, METHOD_BUFFERED, FILE_ANY_ACCESS)  // 0x1B00C8
#define IOCTL_QCOM_UART_CLOCKS_ON  CTL_CODE(FILE_DEVICE_SERIAL_PORT, 51, METHOD_BUFFERED, FILE_ANY_ACCESS)  // 0x1B00CC
#define IOCTL_QCOM_UART_CLOCKS_OFF CTL_CODE(FILE_DEVICE_SERIAL_PORT, 52, METHOD_BUFFERED, FILE_ANY_ACCESS)  // 0x1B00D0
C_ASSERT(HCI_CHUNK_BYTES == GENI_TX_CHUNK_BYTES);
C_ASSERT(IOCTL_QCOM_UART_PRIVATE == 0x1B00C8);
C_ASSERT(IOCTL_QCOM_UART_CLOCKS_ON == 0x1B00CC);
C_ASSERT(IOCTL_QCOM_UART_CLOCKS_OFF == 0x1B00D0);

// Bluetooth's driver waits for "event 1": the chip has woken the port by sending something.
#define SUPPORTED_WAIT_EVENTS  (SERIAL_EV_RXCHAR | SERIAL_EV_BREAK | SERIAL_EV_ERR | SERIAL_EV_EVENT1)
#define RECEIVE_WAIT_EVENTS    (SERIAL_EV_RXCHAR | SERIAL_EV_EVENT1)

// ACPI UART connection descriptor (ACPI specification, "UART Serial Bus Connection").
#define UART_SERIAL_BUS_TYPE           0x03
#define UART_FLAGS_FLOW_MASK           0x0003
#define UART_FLAGS_FLOW_HARDWARE       0x0001

#pragma pack(push, 1)
typedef struct {
    PNP_SERIAL_BUS_DESCRIPTOR SerialBusDescriptor;
    ULONG                     BaudRate;
    USHORT                    RxBufferSize;
    USHORT                    TxBufferSize;
    UCHAR                     Parity;
    UCHAR                     SerialLinesEnabled;
} UART_CONNECTION_DESCRIPTOR;
#pragma pack(pop)

typedef struct {
    ULONG Interrupts;
    ULONG ReceivedBytes;
    ULONG SentBytes;
    ULONG Overruns;
    ULONG LineErrors;
    ULONG Breaks;
    ULONG RingFull;
} UART_COUNTERS;

typedef struct {
    WDFDEVICE         Device;
    WDFINTERRUPT      Interrupt;
    WDFWORKITEM       ReportWork;           // writes the counters to the log
    SERCX2PIORECEIVE  PioReceive;
    SERCX2PIOTRANSMIT PioTransmit;
    GENI_UART         Uart;
    LONG              PreprocessedRequests;      // device control requests seen before SerCx2, interlocked

    // Everything below is protected by the interrupt lock.
    BOOLEAN           Running;              // registers mapped, engine initialised
    BOOLEAN           CtsAtStart;
    ULONG             Starts;
    UART_CLOCK_PLAN   Clock;
    UART_FLOW         Flow;
    SERIAL_HANDFLOW   Handflow;
    ULONG             WaitMask;
    ULONG             PendingEvents;
    ULONG             Errors;               // SERIAL_ERROR_*, for GET_COMMSTATUS
    BOOLEAN           ReceivePaused;        // ring full: the FIFO holds the rest, then RTS stops the chip
    BOOLEAN           ReceiveNotify;        // SerCx2 waits for SerCx2PioReceiveReady
    BOOLEAN           TransmitActive;
    BOOLEAN           TransmitIsVoice;      // the active transmit is ours, not SerCx2's
    BOOLEAN           TransmitNotify;       // SerCx2 waits for SerCx2PioTransmitReady
    BOOLEAN           DrainNotify;          // SerCx2 waits for SerCx2PioTransmitDrainFifoComplete
    UART_COUNTERS     Counters;
    UART_REPORT       Report;
    UART_RING         Ring;
    HCI_WATCH         Hci;
    BOOLEAN           ExchangingVoice;      // on some processor, see ExchangeVoice
} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, GetContext)

typedef struct {
    PDEVICE_CONTEXT Device;
} PIO_CONTEXT, *PPIO_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(PIO_CONTEXT, GetPioContext)

static PCALLBACK_OBJECT mVoice;             // the sound device listens here

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_UNLOAD EvtDriverUnload;
EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE EvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE EvtReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY EvtD0Entry;
EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED EvtD0EntryPostInterruptsEnabled;
EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED EvtD0ExitPreInterruptsDisabled;
EVT_WDFDEVICE_WDM_IRP_PREPROCESS EvtPreprocessDeviceControl;
EVT_WDF_INTERRUPT_ISR EvtInterruptIsr;
EVT_WDF_INTERRUPT_DPC EvtInterruptDpc;
EVT_WDF_INTERRUPT_ENABLE EvtInterruptEnable;
EVT_WDF_INTERRUPT_DISABLE EvtInterruptDisable;
EVT_WDF_WORKITEM EvtReportWork;

EVT_SERCX2_FILEOPEN EvtFileOpen;
EVT_SERCX2_FILECLOSE EvtFileClose;
EVT_SERCX2_APPLY_CONFIG EvtApplyConfig;
EVT_SERCX2_CONTROL EvtControl;
EVT_SERCX2_PURGE_FIFOS EvtPurgeFifos;
EVT_SERCX2_SET_WAIT_MASK EvtSetWaitMask;
EVT_SERCX2_PIO_RECEIVE_READ_BUFFER EvtReadBuffer;
EVT_SERCX2_PIO_RECEIVE_ENABLE_READY_NOTIFICATION EvtReceiveEnableReady;
EVT_SERCX2_PIO_RECEIVE_CANCEL_READY_NOTIFICATION EvtReceiveCancelReady;
EVT_SERCX2_PIO_TRANSMIT_WRITE_BUFFER EvtWriteBuffer;
EVT_SERCX2_PIO_TRANSMIT_ENABLE_READY_NOTIFICATION EvtTransmitEnableReady;
EVT_SERCX2_PIO_TRANSMIT_CANCEL_READY_NOTIFICATION EvtTransmitCancelReady;
EVT_SERCX2_PIO_TRANSMIT_DRAIN_FIFO EvtTransmitDrain;
EVT_SERCX2_PIO_TRANSMIT_CANCEL_DRAIN_FIFO EvtTransmitCancelDrain;
EVT_SERCX2_PIO_TRANSMIT_PURGE_FIFO EvtTransmitPurge;

// ---------------------------------------------------------------- port state (interrupt lock held)

// Take what the FIFO holds.  If the ring is full, leave the rest there and stop asking.  The DPC
// wakes a waiting read, also when this was not called by the interrupt handler.
static void ReceiveLocked(PDEVICE_CONTEXT C)
{
    ULONG   Got = GeniDrainReceive(&C->Uart, &C->Ring);
    BOOLEAN Full;

    C->Counters.ReceivedBytes += Got;
    if (Got != 0) {
        if (HciFilterReceived(&C->Hci, &C->Ring, Got) != 0) {
            C->PendingEvents |= RECEIVE_WAIT_EVENTS;
        }
        (void)WdfInterruptQueueDpcForIsr(C->Interrupt);
    }
    Full = RingSpace(&C->Ring) == 0;
    if (Full != C->ReceivePaused) {
        C->ReceivePaused = Full;
        GeniEnableInterrupts(&C->Uart, !Full);
        if (Full) {
            C->Counters.RingFull++;
        }
    }
}

static BOOLEAN ProgramClockLocked(PDEVICE_CONTEXT C, const UART_CLOCK_PLAN *Plan)
{
    BOOLEAN Ok;

    GeniStopReceive(&C->Uart);
    ReceiveLocked(C);                       // bytes that came in at the old rate
    Ok = GeniSetClock(&C->Uart, Plan);
    if (Ok) {
        C->Clock = *Plan;
    }
    HciReset(&C->Hci);
    GeniStartReceive(&C->Uart);
    return Ok;
}

// No "done" interrupt follows a cancel, so the DPC is queued here for whoever waits for the end.
static ULONG CancelTransmitLocked(PDEVICE_CONTEXT C)
{
    ULONG Left = 0;

    if (C->Running && C->TransmitActive && !C->TransmitIsVoice) {
        Left = GeniCancelTransmit(&C->Uart);
        C->TransmitActive = FALSE;
        C->Hci.FromHost.Count = 0;          // the next byte starts a new packet
        C->Hci.FromHost.Total = 0;
        (void)WdfInterruptQueueDpcForIsr(C->Interrupt);
    }
    return Left;
}

static void StartTransmitLocked(PDEVICE_CONTEXT C, const UCHAR *Data, ULONG Length, BOOLEAN IsVoice)
{
    C->TransmitActive = TRUE;
    C->TransmitIsVoice = IsVoice;
    C->Counters.SentBytes += Length;
    GeniStartTransmit(&C->Uart, Data, Length);
}

// Voice goes out between two packets of Windows.
static void SendVoiceLocked(PDEVICE_CONTEXT C)
{
    UCHAR Chunk[HCI_CHUNK_BYTES];
    ULONG Length;

    if (!C->Running || C->TransmitActive) {
        return;
    }
    Length = HciNextVoice(&C->Hci, Chunk);
    if (Length != 0) {
        StartTransmitLocked(C, Chunk, Length, TRUE);
    }
}

static BOOLEAN IsTransmitReadyLocked(const DEVICE_CONTEXT *C)
{
    return !C->TransmitActive && !HciVoiceIsPartlySent(&C->Hci);
}

static NTSTATUS SetBaud(PDEVICE_CONTEXT C, ULONG Baud)
{
    UART_CLOCK_PLAN Plan;
    NTSTATUS        Status = STATUS_SUCCESS;

    if (!UartPlanClock(Baud, &Plan)) {
        LogF("baud %lu not possible", Baud);
        return STATUS_INVALID_PARAMETER;
    }
    WdfInterruptAcquireLock(C->Interrupt);
    if (!C->Running) {
        C->Clock = Plan;                    // programmed when the device starts
    } else if (C->TransmitActive) {
        Status = STATUS_DEVICE_BUSY;
    } else if (!ProgramClockLocked(C, &Plan)) {
        Status = STATUS_IO_DEVICE_ERROR;
    }
    WdfInterruptReleaseLock(C->Interrupt);
    LogF("baud %lu -> %u (clock %u / %u): %08x", Baud, Plan.ActualBaud, Plan.ClockHz, Plan.Divider, Status);
    return Status;
}

static NTSTATUS SetHandflow(PDEVICE_CONTEXT C, const SERIAL_HANDFLOW *Handflow)
{
    UART_FLOW Flow;

    LogF("handflow %08x %08x limits %ld %ld", Handflow->ControlHandShake, Handflow->FlowReplace,
         Handflow->XonLimit, Handflow->XoffLimit);
    if (!UartFlowFromHandflow(Handflow->ControlHandShake, Handflow->FlowReplace, &Flow)) {
        return STATUS_INVALID_PARAMETER;
    }
    WdfInterruptAcquireLock(C->Interrupt);
    C->Handflow = *Handflow;
    C->Flow = Flow;
    if (C->Running) {
        GeniSetFlow(&C->Uart, &Flow);
    }
    WdfInterruptReleaseLock(C->Interrupt);
    return STATUS_SUCCESS;
}

// Setting RTS gives it back to the hardware if RTS handshake is selected.
static void SetRts(PDEVICE_CONTEXT C, BOOLEAN Ready)
{
    BOOLEAN Handshake;

    WdfInterruptAcquireLock(C->Interrupt);
    Handshake = (C->Handflow.FlowReplace & SERIAL_RTS_MASK) == SERIAL_RTS_HANDSHAKE;
    C->Flow.Rts = !Ready ? UartRtsNotReady : (Handshake ? UartRtsAutomatic : UartRtsReady);
    if (C->Running) {
        GeniSetFlow(&C->Uart, &C->Flow);
    }
    WdfInterruptReleaseLock(C->Interrupt);
}

// ---------------------------------------------------------------- interrupt

BOOLEAN EvtInterruptIsr(WDFINTERRUPT Interrupt, ULONG MessageId)
{
    PDEVICE_CONTEXT C = GetContext(WdfInterruptGetDevice(Interrupt));
    GENI_EVENTS     Events;

    UNREFERENCED_PARAMETER(MessageId);
    if (!C->Running) {
        return FALSE;
    }
    Events = GeniTakeEvents(&C->Uart);
    if (!Events.Ours) {
        return FALSE;
    }
    C->Counters.Interrupts++;

    if (Events.Receive) {
        ReceiveLocked(C);
    }
    if (Events.TransmitDone) {
        C->TransmitActive = FALSE;
    }
    if (Events.Break) {
        C->Counters.Breaks++;
        C->Errors |= SERIAL_ERROR_BREAK;
        C->PendingEvents |= SERIAL_EV_BREAK;
    }
    if (Events.Overrun) {
        C->Counters.Overruns++;
        C->Errors |= SERIAL_ERROR_OVERRUN;
        C->PendingEvents |= SERIAL_EV_ERR;
    }
    if (Events.ParityOrFraming) {
        C->Counters.LineErrors++;
        C->Errors |= SERIAL_ERROR_FRAMING;
        C->PendingEvents |= SERIAL_EV_ERR;
    }
    (void)WdfInterruptQueueDpcForIsr(Interrupt);
    return TRUE;
}

// Gives the headset's sound to the sound device and queues what that answers.  The sound device must not be called with
// the interrupt lock held.  One processor at a time, so that the packets stay in order.
static void ExchangeVoice(PDEVICE_CONTEXT C)
{
    SHORT       Heard[HCI_PACKET_MAX / sizeof(SHORT)];
    SHORT       Reply[HCI_PACKET_MAX / sizeof(SHORT)];
    const ULONG Head = HCI_VOICE_HEAD_BYTES / sizeof(SHORT);
    MUNCH_VOICE Voice = { sizeof(Voice), 0, Heard + Head, Reply + Head };
    ULONG       Length;

    WdfInterruptAcquireLock(C->Interrupt);
    while (!C->ExchangingVoice) {
        Length = HciTakeVoice(&C->Hci, (UCHAR *)Heard);
        if (Length == 0) {
            break;
        }
        C->ExchangingVoice = TRUE;
        WdfInterruptReleaseLock(C->Interrupt);

        RtlZeroMemory(Reply, sizeof(Reply));
        RtlCopyMemory(Reply, Heard, HCI_VOICE_HEAD_BYTES);
        Voice.Count = (Length - HCI_VOICE_HEAD_BYTES) / sizeof(SHORT);
        ExNotifyCallback(mVoice, &Voice, NULL);

        WdfInterruptAcquireLock(C->Interrupt);
        C->ExchangingVoice = FALSE;
        (void)HciQueueVoice(&C->Hci, (UCHAR *)Reply, Length);
    }
    WdfInterruptReleaseLock(C->Interrupt);
}

// Each "ready" call answers exactly one request of SerCx2: the flag is cleared under the lock
// before the call, so that a cancel can tell whether the call is still to come.
VOID EvtInterruptDpc(WDFINTERRUPT Interrupt, WDFOBJECT AssociatedObject)
{
    PDEVICE_CONTEXT C = GetContext(WdfInterruptGetDevice(Interrupt));
    BOOLEAN         ReceiveReady;
    BOOLEAN         TransmitReady;
    BOOLEAN         Drained;
    BOOLEAN         Report;
    ULONG           Events;

    UNREFERENCED_PARAMETER(AssociatedObject);

    ExchangeVoice(C);
    WdfInterruptAcquireLock(Interrupt);
    SendVoiceLocked(C);
    ReceiveReady = C->ReceiveNotify && RingCount(&C->Ring) != 0;
    if (ReceiveReady) {
        C->ReceiveNotify = FALSE;
    }
    TransmitReady = C->TransmitNotify && IsTransmitReadyLocked(C);
    if (TransmitReady) {
        C->TransmitNotify = FALSE;
    }
    Drained = C->DrainNotify && !C->TransmitActive;
    if (Drained) {
        C->DrainNotify = FALSE;
    }
    Events = C->PendingEvents & C->WaitMask;
    C->PendingEvents = 0;
    Report = UartReportDue(&C->Report, C->Counters.Overruns + C->Counters.LineErrors, C->Counters.ReceivedBytes) != 0 ||
             HciHasNews(&C->Hci);
    WdfInterruptReleaseLock(Interrupt);

    // A new wait mask may be set on another processor right here.  Its waiter could then see an
    // event of the old mask: one early wake-up, which the Bluetooth driver answers with a read.
    if (Events != 0) {
        SerCx2CompleteWait(C->Device, Events);
    }
    if (ReceiveReady) {
        SerCx2PioReceiveReady(C->PioReceive);
    }
    if (TransmitReady) {
        SerCx2PioTransmitReady(C->PioTransmit);
    }
    if (Drained) {
        SerCx2PioTransmitDrainFifoComplete(C->PioTransmit);
    }
    if (Report) {
        WdfWorkItemEnqueue(C->ReportWork);
    }
}

static void LogCounters(PDEVICE_CONTEXT C, const char *When)
{
    UART_COUNTERS N;

    WdfInterruptAcquireLock(C->Interrupt);
    N = C->Counters;
    WdfInterruptReleaseLock(C->Interrupt);
    LogF("%s: %lu interrupts, %lu received, %lu sent, %lu overruns, %lu line errors, %lu breaks, %lu times full",
         When, N.Interrupts, N.ReceivedBytes, N.SentBytes, N.Overruns, N.LineErrors, N.Breaks, N.RingFull);
}

static void LogPacket(const HCI_RECORD *Record)
{
    char  Text[2 * HCI_RECORD_BYTES + 1];
    ULONG Length = min(Record->Length, HCI_RECORD_BYTES);
    ULONG I;

    for (I = 0; I < Length; I++) {
        Text[2 * I] = "0123456789abcdef"[Record->Data[I] >> 4];
        Text[2 * I + 1] = "0123456789abcdef"[Record->Data[I] & 15];
    }
    Text[2 * Length] = 0;
    LogF("call: %s %s", Record->FromChip ? "chip" : "host", Text);
}

static void LogCallAudio(PDEVICE_CONTEXT C)
{
    HCI_RECORD      Record;
    HCI_VOICE_COUNT Voice = { 0 };
    BOOLEAN         HasRecord;
    BOOLEAN         HasVoice;

    do {
        WdfInterruptAcquireLock(C->Interrupt);
        HasRecord = HciTakeRecord(&C->Hci, &Record) != 0;
        HasVoice = !HasRecord && HciTakeVoiceCount(&C->Hci, &Voice);
        WdfInterruptReleaseLock(C->Interrupt);
        if (HasRecord) {
            LogPacket(&Record);
        }
    } while (HasRecord);
    if (HasVoice) {
        LogF("result: voice link: %lu packets, %lu bytes, %lu damaged, loudest %lu; %lu sent, %lu dropped",
             Voice.Received, Voice.ReceivedBytes, Voice.Damaged, Voice.Peak, Voice.Sent, Voice.Dropped);
    }
}

// The port stays open until Windows stops, and nothing is logged then, so the counters are written
// on the way.
VOID EvtReportWork(WDFWORKITEM WorkItem)
{
    PDEVICE_CONTEXT C = GetContext(WdfWorkItemGetParentObject(WorkItem));
    ULONG           Lost;

    WdfInterruptAcquireLock(C->Interrupt);
    Lost = (C->Hci.FromHost.Lost || C->Hci.FromChip.Lost) ? 1 : 0;
    WdfInterruptReleaseLock(C->Interrupt);
    LogCallAudio(C);
    LogCounters(C, Lost == 0 ? "traffic" : "traffic (packets not understood)");
}

NTSTATUS EvtInterruptEnable(WDFINTERRUPT Interrupt, WDFDEVICE Device)       // interrupt lock held
{
    PDEVICE_CONTEXT C = GetContext(Device);

    UNREFERENCED_PARAMETER(Interrupt);
    GeniEnableInterrupts(&C->Uart, !C->ReceivePaused);
    return STATUS_SUCCESS;
}

NTSTATUS EvtInterruptDisable(WDFINTERRUPT Interrupt, WDFDEVICE Device)      // interrupt lock held
{
    UNREFERENCED_PARAMETER(Interrupt);
    GeniDisableInterrupts(&GetContext(Device)->Uart);
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------- receive

ULONG EvtReadBuffer(SERCX2PIORECEIVE PioReceive, PUCHAR Buffer, ULONG Length)
{
    PDEVICE_CONTEXT C = GetPioContext(PioReceive)->Device;
    ULONG           Got;

    WdfInterruptAcquireLock(C->Interrupt);
    Got = RingGet(&C->Ring, Buffer, Length);
    if (C->ReceivePaused && C->Running) {
        ReceiveLocked(C);                   // there is room again
    }
    WdfInterruptReleaseLock(C->Interrupt);
    return Got;
}

VOID EvtReceiveEnableReady(SERCX2PIORECEIVE PioReceive)
{
    PDEVICE_CONTEXT C = GetPioContext(PioReceive)->Device;
    BOOLEAN         Ready;

    WdfInterruptAcquireLock(C->Interrupt);
    Ready = RingCount(&C->Ring) != 0;
    C->ReceiveNotify = !Ready;
    WdfInterruptReleaseLock(C->Interrupt);
    if (Ready) {
        SerCx2PioReceiveReady(PioReceive);
    }
}

BOOLEAN EvtReceiveCancelReady(SERCX2PIORECEIVE PioReceive)
{
    PDEVICE_CONTEXT C = GetPioContext(PioReceive)->Device;
    BOOLEAN         Cancelled;

    WdfInterruptAcquireLock(C->Interrupt);
    Cancelled = C->ReceiveNotify;
    C->ReceiveNotify = FALSE;
    WdfInterruptReleaseLock(C->Interrupt);
    return Cancelled;
}

// ---------------------------------------------------------------- transmit

// One FIFO load per transmit command.  The rest of the buffer follows when it is out.
ULONG EvtWriteBuffer(SERCX2PIOTRANSMIT PioTransmit, PUCHAR Buffer, ULONG Length)
{
    PDEVICE_CONTEXT C = GetPioContext(PioTransmit)->Device;
    UCHAR           Chunk[HCI_CHUNK_BYTES];
    unsigned int    ChunkLength;
    ULONG           Used = 0;

    WdfInterruptAcquireLock(C->Interrupt);
    if (C->Running && IsTransmitReadyLocked(C) && Length != 0) {
        Used = HciFromHost(&C->Hci, Buffer, Length, Chunk, &ChunkLength);
        if (ChunkLength != 0) {
            StartTransmitLocked(C, Chunk, ChunkLength, FALSE);
        }
    }
    WdfInterruptReleaseLock(C->Interrupt);
    return Used;
}

VOID EvtTransmitEnableReady(SERCX2PIOTRANSMIT PioTransmit)
{
    PDEVICE_CONTEXT C = GetPioContext(PioTransmit)->Device;
    BOOLEAN         Ready;

    WdfInterruptAcquireLock(C->Interrupt);
    Ready = IsTransmitReadyLocked(C);
    C->TransmitNotify = !Ready;
    WdfInterruptReleaseLock(C->Interrupt);
    if (Ready) {
        SerCx2PioTransmitReady(PioTransmit);
    }
}

BOOLEAN EvtTransmitCancelReady(SERCX2PIOTRANSMIT PioTransmit)
{
    PDEVICE_CONTEXT C = GetPioContext(PioTransmit)->Device;
    BOOLEAN         Cancelled;

    WdfInterruptAcquireLock(C->Interrupt);
    Cancelled = C->TransmitNotify;
    C->TransmitNotify = FALSE;
    WdfInterruptReleaseLock(C->Interrupt);
    return Cancelled;
}

VOID EvtTransmitDrain(SERCX2PIOTRANSMIT PioTransmit)
{
    PDEVICE_CONTEXT C = GetPioContext(PioTransmit)->Device;
    BOOLEAN         Drained;

    WdfInterruptAcquireLock(C->Interrupt);
    Drained = !C->TransmitActive;
    C->DrainNotify = !Drained;
    WdfInterruptReleaseLock(C->Interrupt);
    if (Drained) {
        SerCx2PioTransmitDrainFifoComplete(PioTransmit);
    }
}

BOOLEAN EvtTransmitCancelDrain(SERCX2PIOTRANSMIT PioTransmit)
{
    PDEVICE_CONTEXT C = GetPioContext(PioTransmit)->Device;
    BOOLEAN         Cancelled;

    WdfInterruptAcquireLock(C->Interrupt);
    Cancelled = C->DrainNotify;
    C->DrainNotify = FALSE;
    WdfInterruptReleaseLock(C->Interrupt);
    return Cancelled;
}

VOID EvtTransmitPurge(SERCX2PIOTRANSMIT PioTransmit, ULONG BytesAlreadyTransmittedToHardware)
{
    PDEVICE_CONTEXT C = GetPioContext(PioTransmit)->Device;
    ULONG           Left;

    WdfInterruptAcquireLock(C->Interrupt);
    Left = CancelTransmitLocked(C);
    WdfInterruptReleaseLock(C->Interrupt);
    SerCx2PioTransmitPurgeFifoComplete(PioTransmit, min(Left, BytesAlreadyTransmittedToHardware));
}

// ---------------------------------------------------------------- SerCx2 device callbacks

VOID EvtPurgeFifos(WDFDEVICE Device, BOOLEAN PurgeRxFifo, BOOLEAN PurgeTxFifo)
{
    PDEVICE_CONTEXT C = GetContext(Device);

    WdfInterruptAcquireLock(C->Interrupt);
    if (PurgeRxFifo) {
        if (C->Running) {
            ReceiveLocked(C);               // the filter has to see everything
        }
        RingReset(&C->Ring);
        C->PendingEvents &= ~RECEIVE_WAIT_EVENTS;
        if (C->Running) {
            ReceiveLocked(C);               // ends a pause
        }
    }
    if (PurgeTxFifo) {
        (void)CancelTransmitLocked(C);
    }
    WdfInterruptReleaseLock(C->Interrupt);
}

VOID EvtSetWaitMask(WDFDEVICE Device, WDFREQUEST Request, ULONG WaitMask)
{
    PDEVICE_CONTEXT C = GetContext(Device);

    if ((WaitMask & ~SUPPORTED_WAIT_EVENTS) != 0) {
        LogF("wait mask %08x not supported", WaitMask);
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }
    WdfInterruptAcquireLock(C->Interrupt);
    C->WaitMask = WaitMask;
    C->PendingEvents = 0;
    WdfInterruptReleaseLock(C->Interrupt);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

NTSTATUS EvtFileOpen(WDFDEVICE Device)
{
    PDEVICE_CONTEXT C = GetContext(Device);
    ULONG           Preprocessed = (ULONG)C->PreprocessedRequests;

    WdfInterruptAcquireLock(C->Interrupt);
    RtlZeroMemory(&C->Counters, sizeof(C->Counters));
    UartReportReset(&C->Report);
    C->Errors = 0;
    C->WaitMask = 0;
    WdfInterruptReleaseLock(C->Interrupt);
    LogF("port opened: start %lu, chip %s at start, device control handler called %lu times", C->Starts,
         C->CtsAtStart ? "ready (cts)" : "not ready (cts)", Preprocessed);
    return STATUS_SUCCESS;
}

VOID EvtFileClose(WDFDEVICE Device)
{
    PDEVICE_CONTEXT C = GetContext(Device);

    WdfInterruptAcquireLock(C->Interrupt);
    C->WaitMask = 0;
    WdfInterruptReleaseLock(C->Interrupt);
    LogF("port closed: %ld device control requests seen first", C->PreprocessedRequests);
    LogCounters(C, "  total");
}

// The settings of the client's UARTSerialBus entry in ACPI.
NTSTATUS EvtApplyConfig(WDFDEVICE Device, PVOID ConnectionParameters)
{
    PDEVICE_CONTEXT                              C = GetContext(Device);
    PRH_QUERY_CONNECTION_PROPERTIES_OUTPUT_BUFFER Connection = ConnectionParameters;
    const UART_CONNECTION_DESCRIPTOR            *Descriptor;
    SERIAL_HANDFLOW                              Handflow = { 0 };
    NTSTATUS                                     Status;

    if (Connection == NULL || Connection->PropertiesLength < sizeof(UART_CONNECTION_DESCRIPTOR)) {
        LogF("connection settings missing or too short");
        return STATUS_INVALID_PARAMETER;
    }
    Descriptor = (const UART_CONNECTION_DESCRIPTOR *)Connection->ConnectionProperties;
    if (Descriptor->SerialBusDescriptor.SerialBusType != UART_SERIAL_BUS_TYPE) {
        LogF("connection is bus type %u, not a UART", Descriptor->SerialBusDescriptor.SerialBusType);
        return STATUS_INVALID_PARAMETER;
    }
    if ((Descriptor->SerialBusDescriptor.TypeSpecificFlags & UART_FLAGS_FLOW_MASK) == UART_FLAGS_FLOW_HARDWARE) {
        Handflow.ControlHandShake = SERIAL_CTS_HANDSHAKE;
        Handflow.FlowReplace = SERIAL_RTS_HANDSHAKE;
    } else {
        Handflow.FlowReplace = SERIAL_RTS_CONTROL;
    }
    Status = SetHandflow(C, &Handflow);
    if (NT_SUCCESS(Status)) {
        Status = SetBaud(C, Descriptor->BaudRate);
    }
    return Status;
}

// ---------------------------------------------------------------- serial requests

// Buffer of a request, or a failure status.
#define INPUT_BUFFER(Request, Pointer)  \
    WdfRequestRetrieveInputBuffer((Request), sizeof(*(Pointer)), (PVOID *)&(Pointer), NULL)
#define OUTPUT_BUFFER(Request, Pointer) \
    WdfRequestRetrieveOutputBuffer((Request), sizeof(*(Pointer)), (PVOID *)&(Pointer), NULL)

static NTSTATUS ControlSetBaud(PDEVICE_CONTEXT C, WDFREQUEST Request)
{
    PSERIAL_BAUD_RATE Baud;
    NTSTATUS          Status = INPUT_BUFFER(Request, Baud);

    return NT_SUCCESS(Status) ? SetBaud(C, Baud->BaudRate) : Status;
}

static NTSTATUS ControlGetBaud(PDEVICE_CONTEXT C, WDFREQUEST Request, ULONG_PTR *Information)
{
    PSERIAL_BAUD_RATE Baud;
    NTSTATUS          Status = OUTPUT_BUFFER(Request, Baud);

    if (NT_SUCCESS(Status)) {
        Baud->BaudRate = C->Clock.ActualBaud;
        *Information = sizeof(*Baud);
    }
    return Status;
}

static NTSTATUS ControlSetHandflow(PDEVICE_CONTEXT C, WDFREQUEST Request)
{
    PSERIAL_HANDFLOW Handflow;
    NTSTATUS         Status = INPUT_BUFFER(Request, Handflow);

    return NT_SUCCESS(Status) ? SetHandflow(C, Handflow) : Status;
}

static NTSTATUS ControlGetHandflow(PDEVICE_CONTEXT C, WDFREQUEST Request, ULONG_PTR *Information)
{
    PSERIAL_HANDFLOW Handflow;
    NTSTATUS         Status = OUTPUT_BUFFER(Request, Handflow);

    if (NT_SUCCESS(Status)) {
        WdfInterruptAcquireLock(C->Interrupt);
        *Handflow = C->Handflow;
        WdfInterruptReleaseLock(C->Interrupt);
        *Information = sizeof(*Handflow);
    }
    return Status;
}

// 8N1 is all there is.
static NTSTATUS ControlSetLine(WDFREQUEST Request)
{
    PSERIAL_LINE_CONTROL Line;
    NTSTATUS             Status = INPUT_BUFFER(Request, Line);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    if (Line->WordLength != 8 || Line->Parity != NO_PARITY || Line->StopBits != STOP_BIT_1) {
        LogF("line %u/%u/%u not supported", Line->WordLength, Line->Parity, Line->StopBits);
        return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS ControlGetLine(WDFREQUEST Request, ULONG_PTR *Information)
{
    PSERIAL_LINE_CONTROL Line;
    NTSTATUS             Status = OUTPUT_BUFFER(Request, Line);

    if (NT_SUCCESS(Status)) {
        Line->WordLength = 8;
        Line->Parity = NO_PARITY;
        Line->StopBits = STOP_BIT_1;
        *Information = sizeof(*Line);
    }
    return Status;
}

static NTSTATUS ControlGetCommStatus(PDEVICE_CONTEXT C, WDFREQUEST Request, ULONG_PTR *Information)
{
    PSERIAL_STATUS Port;
    NTSTATUS       Status = OUTPUT_BUFFER(Request, Port);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    RtlZeroMemory(Port, sizeof(*Port));
    WdfInterruptAcquireLock(C->Interrupt);
    Port->Errors = C->Errors;
    C->Errors = 0;
    Port->AmountInInQueue = RingCount(&C->Ring);
    WdfInterruptReleaseLock(C->Interrupt);
    *Information = sizeof(*Port);
    return STATUS_SUCCESS;
}

// The state of the CTS input, or of the RTS output.
static NTSTATUS ControlGetLineState(PDEVICE_CONTEXT C, WDFREQUEST Request, ULONG IoControlCode, ULONG_PTR *Information)
{
    PULONG   State;
    NTSTATUS Status = OUTPUT_BUFFER(Request, State);
    ULONG    Value = 0;

    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    WdfInterruptAcquireLock(C->Interrupt);
    if (IoControlCode == IOCTL_SERIAL_GET_DTRRTS) {
        Value = (C->Flow.Rts != UartRtsNotReady) ? SERIAL_RTS_STATE : 0;
    } else if (C->Running && GeniCtsAsserted(&C->Uart)) {
        Value = SERIAL_CTS_STATE;
    }
    WdfInterruptReleaseLock(C->Interrupt);
    *State = Value;
    *Information = sizeof(*State);
    return STATUS_SUCCESS;
}

static NTSTATUS ControlGetProperties(WDFREQUEST Request, ULONG_PTR *Information)
{
    PSERIAL_COMMPROP Properties;
    NTSTATUS         Status = OUTPUT_BUFFER(Request, Properties);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    RtlZeroMemory(Properties, sizeof(*Properties));
    Properties->PacketLength = sizeof(*Properties);
    Properties->PacketVersion = 2;
    Properties->ServiceMask = SERIAL_SP_SERIALCOMM;
    Properties->MaxTxQueue = GENI_TX_CHUNK_BYTES;
    Properties->MaxRxQueue = UART_RING_SIZE;
    Properties->CurrentTxQueue = GENI_TX_CHUNK_BYTES;
    Properties->CurrentRxQueue = UART_RING_SIZE;
    Properties->MaxBaud = SERIAL_BAUD_USER;
    Properties->SettableBaud = SERIAL_BAUD_9600 | SERIAL_BAUD_115200 | SERIAL_BAUD_USER;
    Properties->ProvSubType = SERIAL_SP_UNSPECIFIED;
    Properties->ProvCapabilities = SERIAL_PCF_RTSCTS | SERIAL_PCF_TOTALTIMEOUTS | SERIAL_PCF_INTTIMEOUTS;
    Properties->SettableParams = SERIAL_SP_BAUD | SERIAL_SP_HANDSHAKING;
    Properties->SettableData = SERIAL_DATABITS_8;
    Properties->SettableStopParity = SERIAL_STOPBITS_10 | SERIAL_PARITY_NONE;
    *Information = sizeof(*Properties);
    return STATUS_SUCCESS;
}

NTSTATUS EvtControl(WDFDEVICE Device, WDFREQUEST Request, size_t OutputBufferLength, size_t InputBufferLength,
                    ULONG IoControlCode)
{
    PDEVICE_CONTEXT C = GetContext(Device);
    ULONG_PTR       Information = 0;
    NTSTATUS        Status;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    switch (IoControlCode) {
    case IOCTL_SERIAL_SET_BAUD_RATE:
        Status = ControlSetBaud(C, Request);
        break;
    case IOCTL_SERIAL_GET_BAUD_RATE:
        Status = ControlGetBaud(C, Request, &Information);
        break;
    case IOCTL_SERIAL_SET_HANDFLOW:
        Status = ControlSetHandflow(C, Request);
        break;
    case IOCTL_SERIAL_GET_HANDFLOW:
        Status = ControlGetHandflow(C, Request, &Information);
        break;
    case IOCTL_SERIAL_SET_LINE_CONTROL:
        Status = ControlSetLine(Request);
        break;
    case IOCTL_SERIAL_GET_LINE_CONTROL:
        Status = ControlGetLine(Request, &Information);
        break;
    case IOCTL_SERIAL_GET_COMMSTATUS:
        Status = ControlGetCommStatus(C, Request, &Information);
        break;
    case IOCTL_SERIAL_GET_MODEMSTATUS:
    case IOCTL_SERIAL_GET_DTRRTS:
        Status = ControlGetLineState(C, Request, IoControlCode, &Information);
        break;
    case IOCTL_SERIAL_GET_PROPERTIES:
        Status = ControlGetProperties(Request, &Information);
        break;
    case IOCTL_SERIAL_SET_RTS:
    case IOCTL_SERIAL_CLR_RTS:
        SetRts(C, IoControlCode == IOCTL_SERIAL_SET_RTS);
        Status = STATUS_SUCCESS;
        break;
    case IOCTL_SERIAL_SET_QUEUE_SIZE:       // the ring has a fixed size, large enough
        Status = STATUS_SUCCESS;
        break;
    default:
        LogF("request %08x not supported", IoControlCode);
        Status = STATUS_NOT_SUPPORTED;
        break;
    }
    WdfRequestCompleteWithInformation(Request, Status, Information);
    return Status;
}

// Sees device control requests before SerCx2 does.
NTSTATUS EvtPreprocessDeviceControl(WDFDEVICE Device, PIRP Irp)
{
    ULONG Code = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode;

    InterlockedIncrement(&GetContext(Device)->PreprocessedRequests);

    if (Code == IOCTL_QCOM_UART_PRIVATE || Code == IOCTL_QCOM_UART_CLOCKS_ON || Code == IOCTL_QCOM_UART_CLOCKS_OFF) {
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);
}

// ---------------------------------------------------------------- PnP and power

NTSTATUS EvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Translated)
{
    PDEVICE_CONTEXT                 C = GetContext(Device);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Memory[MEMORY_RESOURCES] = { NULL };
    ULONG                           Found = 0;
    ULONG                           I;
    NTSTATUS                        Status;

    UNREFERENCED_PARAMETER(Raw);
    for (I = 0; I < WdfCmResourceListGetCount(Translated); I++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Entry = WdfCmResourceListGetDescriptor(Translated, I);

        if (Entry->Type == CmResourceTypeMemory && Found < MEMORY_RESOURCES) {
            Memory[Found++] = Entry;
        }
    }
    if (Found != MEMORY_RESOURCES || Memory[0]->u.Memory.Length < SE_LENGTH ||
        Memory[1]->u.Memory.Length < GCC_LENGTH) {
        LogF("memory resources missing (%lu found)", Found);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    C->Uart.Se = MmMapIoSpaceEx(Memory[0]->u.Memory.Start, SE_LENGTH, PAGE_READWRITE | PAGE_NOCACHE);
    C->Uart.Gcc = MmMapIoSpaceEx(Memory[1]->u.Memory.Start, GCC_LENGTH, PAGE_READWRITE | PAGE_NOCACHE);
    if (C->Uart.Se == NULL || C->Uart.Gcc == NULL) {
        LogF("cannot map the registers");
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Status = GeniCheckEngine(&C->Uart);
    LogF("prepare hardware: %08x%s", Status,
         Status == STATUS_DEVICE_NOT_READY ? " (clock off: does the firmware include MunchBtDxe?)" : "");
    return Status;
}

NTSTATUS EvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Translated)
{
    PDEVICE_CONTEXT C = GetContext(Device);

    UNREFERENCED_PARAMETER(Translated);
    if (C->Uart.Se != NULL) {
        MmUnmapIoSpace((PVOID)C->Uart.Se, SE_LENGTH);
        C->Uart.Se = NULL;
    }
    if (C->Uart.Gcc != NULL) {
        MmUnmapIoSpace((PVOID)C->Uart.Gcc, GCC_LENGTH);
        C->Uart.Gcc = NULL;
    }
    return STATUS_SUCCESS;
}

// The interrupt is not connected yet, so there is nothing to lock against.  No file is written here
// or in the exit callback on success: around sleep and shutdown the disk may not answer.
NTSTATUS EvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    PDEVICE_CONTEXT C = GetContext(Device);
    NTSTATUS        Status = GeniCheckEngine(&C->Uart);     // the firmware may have run again

    UNREFERENCED_PARAMETER(PreviousState);
    if (!NT_SUCCESS(Status)) {
        LogF("start: engine not usable %08x", Status);
        return Status;
    }
    GeniInitialize(&C->Uart);
    GeniDiscardReceive(&C->Uart);
    RingReset(&C->Ring);
    HciReset(&C->Hci);
    C->ReceivePaused = FALSE;
    C->TransmitActive = FALSE;
    GeniSetFlow(&C->Uart, &C->Flow);
    if (!GeniSetClock(&C->Uart, &C->Clock)) {
        LogF("start: the clock generator did not take %u baud", C->Clock.ActualBaud);
        return STATUS_IO_DEVICE_ERROR;
    }
    GeniStartReceive(&C->Uart);
    C->CtsAtStart = GeniCtsAsserted(&C->Uart);
    C->Starts++;
    C->Running = TRUE;
    return STATUS_SUCCESS;
}

// Wakes a transfer that was cut off by the last exit.
NTSTATUS EvtD0EntryPostInterruptsEnabled(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    UNREFERENCED_PARAMETER(PreviousState);
    (void)WdfInterruptQueueDpcForIsr(GetContext(Device)->Interrupt);
    return STATUS_SUCCESS;
}

NTSTATUS EvtD0ExitPreInterruptsDisabled(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    PDEVICE_CONTEXT C = GetContext(Device);

    UNREFERENCED_PARAMETER(TargetState);
    WdfInterruptAcquireLock(C->Interrupt);
    C->TransmitIsVoice = FALSE;             // cancel that, too
    (void)CancelTransmitLocked(C);
    GeniStopReceive(&C->Uart);
    GeniDisableInterrupts(&C->Uart);
    C->Running = FALSE;
    WdfInterruptReleaseLock(C->Interrupt);
    return STATUS_SUCCESS;
}

static NTSTATUS CreateInterrupt(PDEVICE_CONTEXT C)
{
    WDF_INTERRUPT_CONFIG Config;

    WDF_INTERRUPT_CONFIG_INIT(&Config, EvtInterruptIsr, EvtInterruptDpc);
    Config.EvtInterruptEnable = EvtInterruptEnable;
    Config.EvtInterruptDisable = EvtInterruptDisable;
    return WdfInterruptCreate(C->Device, &Config, WDF_NO_OBJECT_ATTRIBUTES, &C->Interrupt);
}

static NTSTATUS CreateReportWork(PDEVICE_CONTEXT C)
{
    WDF_WORKITEM_CONFIG   Config;
    WDF_OBJECT_ATTRIBUTES Attributes;

    UartReportReset(&C->Report);
    WDF_WORKITEM_CONFIG_INIT(&Config, EvtReportWork);
    Config.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = C->Device;
    return WdfWorkItemCreate(&Config, &Attributes, &C->ReportWork);
}

static NTSTATUS CreateSerialObjects(PDEVICE_CONTEXT C)
{
    SERCX2_CONFIG              Config;
    SERCX2_PIO_RECEIVE_CONFIG  Receive;
    SERCX2_PIO_TRANSMIT_CONFIG Transmit;
    WDF_OBJECT_ATTRIBUTES      Attributes;
    NTSTATUS                   Status;

    SERCX2_CONFIG_INIT(&Config, EvtApplyConfig, EvtControl, EvtPurgeFifos);
    Config.EvtSerCx2FileOpen = EvtFileOpen;
    Config.EvtSerCx2FileClose = EvtFileClose;
    Config.EvtSerCx2SetWaitMask = EvtSetWaitMask;
    Status = SerCx2InitializeDevice(C->Device, &Config);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, PIO_CONTEXT);
    SERCX2_PIO_RECEIVE_CONFIG_INIT(&Receive, EvtReadBuffer, EvtReceiveEnableReady, EvtReceiveCancelReady);
    Status = SerCx2PioReceiveCreate(C->Device, &Receive, &Attributes, &C->PioReceive);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    GetPioContext(C->PioReceive)->Device = C;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, PIO_CONTEXT);
    SERCX2_PIO_TRANSMIT_CONFIG_INIT(&Transmit, EvtWriteBuffer, EvtTransmitEnableReady, EvtTransmitCancelReady);
    Transmit.EvtSerCx2PioTransmitDrainFifo = EvtTransmitDrain;
    Transmit.EvtSerCx2PioTransmitCancelDrainFifo = EvtTransmitCancelDrain;
    Transmit.EvtSerCx2PioTransmitPurgeFifo = EvtTransmitPurge;
    Status = SerCx2PioTransmitCreate(C->Device, &Transmit, &Attributes, &C->PioTransmit);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    GetPioContext(C->PioTransmit)->Device = C;
    return STATUS_SUCCESS;
}

NTSTATUS EvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS Power;
    WDF_OBJECT_ATTRIBUTES        Attributes;
    WDFDEVICE                    Device;
    PDEVICE_CONTEXT              C;
    NTSTATUS                     Status;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Power);
    Power.EvtDevicePrepareHardware = EvtPrepareHardware;
    Power.EvtDeviceReleaseHardware = EvtReleaseHardware;
    Power.EvtDeviceD0Entry = EvtD0Entry;
    Power.EvtDeviceD0EntryPostInterruptsEnabled = EvtD0EntryPostInterruptsEnabled;
    Power.EvtDeviceD0ExitPreInterruptsDisabled = EvtD0ExitPreInterruptsDisabled;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &Power);

    Status = WdfDeviceInitAssignWdmIrpPreprocessCallback(Init, EvtPreprocessDeviceControl, IRP_MJ_DEVICE_CONTROL,
                                                         NULL, 0);
    if (NT_SUCCESS(Status)) {
        Status = SerCx2InitializeDeviceInit(Init);
    }
    if (!NT_SUCCESS(Status)) {
        LogF("device init %08x", Status);
        return Status;
    }

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, DEVICE_CONTEXT);
    Status = WdfDeviceCreate(&Init, &Attributes, &Device);
    if (!NT_SUCCESS(Status)) {
        LogF("WdfDeviceCreate %08x", Status);
        return Status;
    }
    C = GetContext(Device);
    C->Device = Device;
    C->Handflow.ControlHandShake = SERIAL_CTS_HANDSHAKE;
    C->Handflow.FlowReplace = SERIAL_RTS_HANDSHAKE;
    (void)UartFlowFromHandflow(C->Handflow.ControlHandShake, C->Handflow.FlowReplace, &C->Flow);
    (void)UartPlanClock(DEFAULT_BAUD, &C->Clock);

    Status = CreateReportWork(C);
    if (NT_SUCCESS(Status)) {
        Status = CreateInterrupt(C);
    }
    if (NT_SUCCESS(Status)) {
        Status = CreateSerialObjects(C);
    }
    LogF("device add %08x, with headset sound", Status);
    return Status;
}

VOID EvtDriverUnload(WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    ObDereferenceObject(mVoice);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;
    NTSTATUS          Status = MunchVoiceOpen(&mVoice);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    WDF_DRIVER_CONFIG_INIT(&Config, EvtDeviceAdd);
    Config.EvtDriverUnload = EvtDriverUnload;
    Status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(Status)) {
        ObDereferenceObject(mVoice);
    }
    return Status;
}
