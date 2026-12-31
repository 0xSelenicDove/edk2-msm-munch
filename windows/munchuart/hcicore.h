/*
 * hcicore - finds call audio in the traffic between Windows and the Bluetooth chip.  No hardware, no Windows API.
 *
 * Windows does not carry call audio on a serial Bluetooth chip: it sets the voice link up and expects the audio to go
 * from the chip straight to the audio hardware.  Here the chip sends it over the serial port instead (HCI voice
 * packets).  They are taken out of the stream before Qualcomm's driver sees them, and others can be put in.
 *
 * Packets on the wire: a type byte, a header with the length, the data (Bluetooth Core, volume 4, part A).  Between two
 * packets single bytes put the port to sleep and wake it (Qualcomm).  If the traffic makes no sense, everything passes
 * through unchanged until HciReset.
 *
 * All functions need the same lock.
 */
#pragma once

#include "uartcore.h"

#define HCI_PACKET_MAX      260U                    // longest packet that is kept as a whole: a voice packet
#define HCI_CHUNK_BYTES     64U                     // one transmit FIFO load
#define HCI_RECORD_BYTES    68U
#define HCI_RECORDS         16U
#define HCI_VOICE_PACKETS   8U

typedef struct {
    unsigned int  Count;                            // bytes of the current packet so far; 0 between packets
    unsigned int  Total;                            // its length; 0 while not known
    int           Lost;
    unsigned char Data[HCI_PACKET_MAX];
} HCI_FRAMES;

typedef struct {
    unsigned char FromChip;
    unsigned char Length;                           // of the packet; Data may hold less
    unsigned char Data[HCI_RECORD_BYTES];           // without Bluetooth addresses
} HCI_RECORD;

typedef struct {
    unsigned int Received;                          // voice packets
    unsigned int ReceivedBytes;                     // of sound
    unsigned int Damaged;                           // the chip says that data is missing
    unsigned int Peak;                              // loudest sample
    unsigned int Sent;
    unsigned int Dropped;                           // no room
} HCI_VOICE_COUNT;

typedef struct {
    HCI_FRAMES      FromHost;
    HCI_FRAMES      FromChip;
    int             Taking;                         // the current packet from the chip is voice: not for Windows

    int             SetupPending;
    int             Up;
    unsigned int    Handle;
    unsigned int    AirMode;
    int             ForcePath;                      // rewrite the setup so that the chip uses the serial port
    int             ForceFailures;
    int             HideOpcode;                     // the answer to a rewritten command must name the original one
    HCI_VOICE_COUNT Voice;
    int             VoiceEnded;                     // Voice is final and not reported yet

    unsigned char   Queue[HCI_VOICE_PACKETS][HCI_PACKET_MAX];
    unsigned int    QueueHead;                      // free-running
    unsigned int    QueueTail;
    unsigned int    QueueOffset;                    // sent bytes of the packet at the tail

    HCI_RECORD      Records[HCI_RECORDS];
    unsigned int    RecordHead;
    unsigned int    RecordTail;
    unsigned int    RecordsLost;
} HCI_WATCH;

// Forgets the traffic and the link, but not ForcePath and the records.
void HciReset(HCI_WATCH *W);

// The newest Added bytes in the ring came from the chip.  Voice is taken out.  Returns how many are left.
unsigned int HciFilterReceived(HCI_WATCH *W, UART_RING *Ring, unsigned int Added);

// Bytes from Windows to the chip.  Returns how many of them were used (at least 1); Out holds what to send for them, up
// to HCI_CHUNK_BYTES, maybe nothing.  Not while HciVoiceIsPartlySent.
unsigned int HciFromHost(HCI_WATCH *W, const unsigned char *In, unsigned int Length, unsigned char *Out,
                         unsigned int *OutLength);

// Voice to the chip: a whole packet with its type byte.  Returns 0 if there is no link or no room.
int          HciQueueVoice(HCI_WATCH *W, const unsigned char *Packet, unsigned int Length);
// The next piece of voice to send, up to HCI_CHUNK_BYTES.  0 if there is none or Windows is in the middle of a packet.
unsigned int HciNextVoice(HCI_WATCH *W, unsigned char *Out);
int          HciVoiceIsPartlySent(const HCI_WATCH *W);

// For the log.
int HciHasNews(const HCI_WATCH *W);
int HciTakeRecord(HCI_WATCH *W, HCI_RECORD *To);
int HciTakeVoiceCount(HCI_WATCH *W, HCI_VOICE_COUNT *Count);
