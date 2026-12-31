/* hcicore - see hcicore.h */
#include "hcicore.h"

#define TYPE_COMMAND          0x01U
#define TYPE_DATA             0x02U
#define TYPE_VOICE            0x03U
#define TYPE_EVENT            0x04U
#define SLEEP_ACK             0xFCU                 // single bytes, Qualcomm
#define SLEEP_WAKE            0xFDU
#define SLEEP_SLEEP           0xFEU

#define EVENT_DISCONNECTED    0x05U
#define EVENT_COMPLETE        0x0EU
#define EVENT_STATUS          0x0FU
#define EVENT_VOICE_UP        0x2CU
#define EVENT_VOICE_CHANGED   0x2DU

#define COMMAND_SETUP         0x0428U
#define COMMAND_ACCEPT        0x0429U
#define COMMAND_REJECT        0x042AU
#define COMMAND_SETUP_NEW     0x043DU               // "enhanced": names the path of the sound
#define COMMAND_ACCEPT_NEW    0x043EU
#define COMMAND_VOICE_SETTING 0x0C26U
#define COMMAND_VOICE_FLOW    0x0C2FU
#define COMMAND_BUFFER_SIZE   0x1005U
#define VENDOR_GROUP          0x3FU
#define VENDOR_DOWNLOAD       0xFC00U

#define SETUP_BYTES           21U                   // with type byte and header
#define SETUP_NEW_BYTES       63U
#define COMMAND_HEAD_BYTES    4U
#define VOICE_HEAD_BYTES      4U
#define VOICE_UP_BYTES        20U
#define DISCONNECTED_BYTES    7U
#define ADDRESS_BYTES         6U
#define HANDLE_MASK           0x0FFFU
#define DAMAGED_MASK          0x30U                 // in the upper byte of the handle
#define AIR_CVSD              2U
#define AIR_TRANSPARENT       3U
#define VOICE_SETTING_AIR     3U
#define MAX_FORCE_FAILURES    3

static unsigned int Get16(const unsigned char *Data)
{
    return Data[0] | (unsigned int)Data[1] << 8;
}

static void Put16(unsigned char *Data, unsigned int Value)
{
    Data[0] = (unsigned char)Value;
    Data[1] = (unsigned char)(Value >> 8);
}

static void Copy(unsigned char *To, const unsigned char *From, unsigned int Length)
{
    unsigned int I;

    for (I = 0; I < Length; I++) {
        To[I] = From[I];
    }
}

static void Clear(unsigned char *Data, unsigned int Length)
{
    unsigned int I;

    for (I = 0; I < Length; I++) {
        Data[I] = 0;
    }
}

/* --- packets --- */

static int IsSleepByte(unsigned char Byte)
{
    return Byte == SLEEP_ACK || Byte == SLEEP_WAKE || Byte == SLEEP_SLEEP;
}

static unsigned int HeadBytes(unsigned char Type)
{
    switch (Type) {
    case TYPE_COMMAND: return 4;
    case TYPE_DATA:    return 5;
    case TYPE_VOICE:   return 4;
    case TYPE_EVENT:   return 3;
    default:           return 0;
    }
}

// Returns 1 if this byte ends a packet.  The packet stays in Data until the next byte.
static int Put(HCI_FRAMES *F, unsigned char Byte)
{
    unsigned int Head;

    if (F->Lost || (F->Count == 0 && IsSleepByte(Byte))) {
        return 0;
    }
    if (F->Count < HCI_PACKET_MAX) {
        F->Data[F->Count] = Byte;
    }
    F->Count++;
    Head = HeadBytes(F->Data[0]);
    if (Head == 0) {
        F->Lost = 1;
        return 0;
    }
    if (F->Count == Head) {
        F->Total = Head + (F->Data[0] == TYPE_DATA ? Get16(F->Data + 3) : F->Data[Head - 1]);
    }
    if (F->Total == 0 || F->Count < F->Total) {
        return 0;
    }
    F->Count = 0;
    F->Total = 0;
    return 1;
}

static void ResetFrames(HCI_FRAMES *F)
{
    F->Count = 0;
    F->Total = 0;
    F->Lost = 0;
}

static unsigned int PacketBytes(const unsigned char *Packet)
{
    unsigned int Head = HeadBytes(Packet[0]);

    return Head + Packet[Head - 1];                 // not for TYPE_DATA
}

/* --- records --- */

static void Record(HCI_WATCH *W, int FromChip, const unsigned char *Packet, unsigned int Keep, unsigned int Address)
{
    HCI_RECORD  *R = &W->Records[W->RecordHead % HCI_RECORDS];
    unsigned int Length = PacketBytes(Packet);

    if (W->RecordHead - W->RecordTail == HCI_RECORDS) {
        W->RecordsLost++;
        return;
    }
    Clear(R->Data, sizeof(R->Data));
    Keep = Keep < Length ? Keep : Length;
    Copy(R->Data, Packet, Keep < sizeof(R->Data) ? Keep : sizeof(R->Data));
    if (Address != 0) {
        Clear(R->Data + Address, ADDRESS_BYTES);
    }
    R->FromChip = (unsigned char)FromChip;
    R->Length = (unsigned char)Length;
    W->RecordHead++;
}

static int IsVoiceCommand(unsigned int Opcode)
{
    return Opcode == COMMAND_SETUP || Opcode == COMMAND_ACCEPT || Opcode == COMMAND_REJECT ||
           Opcode == COMMAND_SETUP_NEW || Opcode == COMMAND_ACCEPT_NEW || Opcode == COMMAND_VOICE_SETTING ||
           Opcode == COMMAND_VOICE_FLOW || Opcode == COMMAND_BUFFER_SIZE;
}

static void RecordCommand(HCI_WATCH *W, const unsigned char *Packet)
{
    unsigned int Opcode = Get16(Packet + 1);
    int          HasAddress = Opcode == COMMAND_ACCEPT || Opcode == COMMAND_REJECT || Opcode == COMMAND_ACCEPT_NEW;

    if (IsVoiceCommand(Opcode)) {
        Record(W, 0, Packet, HCI_RECORD_BYTES, HasAddress ? COMMAND_HEAD_BYTES : 0);
    } else if (Opcode >> 10 == VENDOR_GROUP && Opcode != VENDOR_DOWNLOAD) {
        Record(W, 0, Packet, COMMAND_HEAD_BYTES, 0);        // its data could be the phone's address
    }
}

int HciHasNews(const HCI_WATCH *W)
{
    return W->RecordHead != W->RecordTail || W->VoiceEnded;
}

int HciTakeRecord(HCI_WATCH *W, HCI_RECORD *To)
{
    if (W->RecordHead == W->RecordTail) {
        return 0;
    }
    *To = W->Records[W->RecordTail % HCI_RECORDS];
    W->RecordTail++;
    return 1;
}

int HciTakeVoiceCount(HCI_WATCH *W, HCI_VOICE_COUNT *Count)
{
    if (!W->VoiceEnded) {
        return 0;
    }
    *Count = W->Voice;
    W->VoiceEnded = 0;
    return 1;
}

/* --- voice to the chip --- */

int HciQueueVoice(HCI_WATCH *W, const unsigned char *Packet, unsigned int Length)
{
    if (!W->Up || Length > HCI_PACKET_MAX || W->QueueHead - W->QueueTail == HCI_VOICE_PACKETS) {
        W->Voice.Dropped++;
        return 0;
    }
    Copy(W->Queue[W->QueueHead % HCI_VOICE_PACKETS], Packet, Length);
    W->QueueHead++;
    return 1;
}

int HciVoiceIsPartlySent(const HCI_WATCH *W)
{
    return W->QueueOffset != 0;
}

unsigned int HciNextVoice(HCI_WATCH *W, unsigned char *Out)
{
    const unsigned char *Packet = W->Queue[W->QueueTail % HCI_VOICE_PACKETS];
    unsigned int         Left;

    if (W->QueueHead == W->QueueTail || W->FromHost.Count != 0 || W->FromHost.Lost) {
        return 0;
    }
    Left = PacketBytes(Packet) - W->QueueOffset;
    if (Left > HCI_CHUNK_BYTES) {
        Copy(Out, Packet + W->QueueOffset, HCI_CHUNK_BYTES);
        W->QueueOffset += HCI_CHUNK_BYTES;
        return HCI_CHUNK_BYTES;
    }
    Copy(Out, Packet + W->QueueOffset, Left);
    W->QueueOffset = 0;
    W->QueueTail++;
    W->Voice.Sent++;
    return Left;
}

// A packet that is partly out must be finished.
static void EmptyQueue(HCI_WATCH *W)
{
    W->QueueHead = W->QueueTail + (W->QueueOffset != 0 ? 1U : 0U);
}

/* --- from the chip --- */

// Returns the sound at half its volume to the headset, so that its wearer can hear that both directions work.
static void SendBack(HCI_WATCH *W, unsigned char *Packet)
{
    unsigned int Length = PacketBytes(Packet);
    unsigned int I;

    Packet[2] &= 0x0F;                              // the chip's comment on the data
    for (I = VOICE_HEAD_BYTES; I + 1 < Length; I += 2) {
        Put16(Packet + I, (unsigned int)((short)Get16(Packet + I) / 2));
    }
    (void)HciQueueVoice(W, Packet, Length);
}

static void VoiceReceived(HCI_WATCH *W, unsigned char *Packet)
{
    unsigned int Length = PacketBytes(Packet);
    unsigned int I;

    W->Voice.Received++;
    W->Voice.ReceivedBytes += Length - VOICE_HEAD_BYTES;
    W->Voice.Damaged += (Packet[2] & DAMAGED_MASK) != 0 ? 1U : 0U;
    for (I = VOICE_HEAD_BYTES; I + 1 < Length; I += 2) {
        int          Sample = (short)Get16(Packet + I);
        unsigned int Distance = (unsigned int)(Sample < 0 ? -Sample : Sample);

        W->Voice.Peak = Distance > W->Voice.Peak ? Distance : W->Voice.Peak;
    }
    if (W->AirMode == AIR_CVSD && (Get16(Packet + 1) & HANDLE_MASK) == W->Handle) {
        SendBack(W, Packet);
    }
}

static void VoiceUp(HCI_WATCH *W, const unsigned char *Packet)
{
    static const HCI_VOICE_COUNT Zero = { 0 };

    Record(W, 1, Packet, HCI_RECORD_BYTES, 6);
    W->SetupPending = 0;
    if (Packet[3] != 0) {
        W->ForceFailures += W->ForcePath ? 1 : 0;
        if (W->ForceFailures == MAX_FORCE_FAILURES) {
            W->ForcePath = 0;
        }
        return;
    }
    W->Up = 1;
    W->Handle = Get16(Packet + 4) & HANDLE_MASK;
    W->AirMode = Packet[VOICE_UP_BYTES - 1];
    W->Voice = Zero;
    W->VoiceEnded = 0;
    W->ForceFailures = 0;
}

static void VoiceDown(HCI_WATCH *W)
{
    W->Up = 0;
    W->VoiceEnded = 1;
    EmptyQueue(W);
    if (W->Voice.Received == 0) {
        W->ForcePath = !W->ForcePath;               // the sound went elsewhere: try the other way next time
    }
}

static void EventReceived(HCI_WATCH *W, const unsigned char *Packet)
{
    unsigned int Length = PacketBytes(Packet);

    if (Packet[1] == EVENT_VOICE_UP && Length >= VOICE_UP_BYTES) {
        VoiceUp(W, Packet);
    } else if (Packet[1] == EVENT_DISCONNECTED && Length >= DISCONNECTED_BYTES && Packet[3] == 0 && W->Up &&
               (Get16(Packet + 4) & HANDLE_MASK) == W->Handle) {
        Record(W, 1, Packet, HCI_RECORD_BYTES, 0);
        VoiceDown(W);
    } else if (Packet[1] == EVENT_STATUS && Length >= 7 && IsVoiceCommand(Get16(Packet + 5))) {
        Record(W, 1, Packet, HCI_RECORD_BYTES, 0);
        W->SetupPending = W->SetupPending && Packet[3] == 0;
    } else if (Packet[1] == EVENT_VOICE_CHANGED ||
               (Packet[1] == EVENT_COMPLETE && Length >= 6 && IsVoiceCommand(Get16(Packet + 4)))) {
        Record(W, 1, Packet, HCI_RECORD_BYTES, 0);
    }
}

// Windows sent the old setup command and must not see an answer to the new one.
static unsigned char HideOpcode(HCI_WATCH *W, unsigned char Byte)
{
    const HCI_FRAMES *F = &W->FromChip;

    if (W->HideOpcode && F->Count == 6 && F->Data[0] == TYPE_EVENT && F->Data[1] == EVENT_STATUS &&
        Byte == (COMMAND_SETUP_NEW & 0xFFU)) {
        W->HideOpcode = 0;
        return COMMAND_SETUP & 0xFFU;
    }
    return Byte;
}

// Returns 1 if the byte is for Windows.
static int FromChip(HCI_WATCH *W, unsigned char *Byte)
{
    HCI_FRAMES *F = &W->FromChip;
    int         Ends;
    int         Taking;

    if (F->Count == 0 && !F->Lost) {
        W->Taking = W->Up && *Byte == TYPE_VOICE;
    }
    Ends = Put(F, *Byte);
    *Byte = HideOpcode(W, *Byte);
    Taking = W->Taking;
    if (Ends) {
        W->Taking = 0;
        if (Taking) {
            VoiceReceived(W, F->Data);
        } else if (F->Data[0] == TYPE_EVENT) {
            EventReceived(W, F->Data);
        }
    }
    return !Taking;
}

unsigned int HciFilterReceived(HCI_WATCH *W, UART_RING *Ring, unsigned int Added)
{
    unsigned int From = Ring->Head - Added;
    unsigned int To = From;

    for (; From != Ring->Head; From++) {
        unsigned char Byte = Ring->Data[From % UART_RING_SIZE];

        if (FromChip(W, &Byte)) {
            Ring->Data[To % UART_RING_SIZE] = Byte;
            To++;
        }
    }
    Added -= Ring->Head - To;
    Ring->Head = To;
    return Added;
}

/* --- from Windows --- */

static void PutCoding(unsigned char *Data, unsigned int Coding)
{
    Clear(Data, 5);
    Data[0] = (unsigned char)Coding;
}

// The sound between us and the chip, in the last part of the new setup command, as Linux describes it.
static void DescribeHostSide(unsigned char *Tail, unsigned int Air)
{
    int          Plain = Air == AIR_CVSD;           // the chip converts to 16-bit samples
    unsigned int Rate = Plain ? 16000U : 8000U;     // bytes per second
    unsigned int Coding = Plain ? 4U : AIR_TRANSPARENT;
    unsigned int I;

    Clear(Tail, 30);
    for (I = 0; I < 2; I++) {                       // in and out
        Put16(Tail + 4 * I, Rate);
        PutCoding(Tail + 8 + 5 * I, Coding);
        Put16(Tail + 18 + 2 * I, 16);           // bits
        Tail[22 + I] = 2;                           // two's complement
    }
    // Left at 0: position of the highest bit (24), path = the serial port (26), transport unit (28).
}

static void ConvertSetup(const unsigned char *Old, unsigned char *New)
{
    unsigned int Air = Old[16] & VOICE_SETTING_AIR;

    Air = Air == 0 ? AIR_CVSD : Air;
    Clear(New, SETUP_NEW_BYTES);
    New[0] = TYPE_COMMAND;
    Put16(New + 1, COMMAND_SETUP_NEW);
    New[3] = SETUP_NEW_BYTES - COMMAND_HEAD_BYTES;
    Copy(New + 4, Old + 4, 10);                     // handle, bandwidths
    PutCoding(New + 14, Air);
    PutCoding(New + 19, Air);
    Put16(New + 24, 60);
    Put16(New + 26, 60);
    DescribeHostSide(New + 28, Air);
    Copy(New + 58, Old + 14, 2);                    // latency
    Copy(New + 60, Old + 19, 2);                    // packet types
    New[62] = Old[18];                              // retransmission
}

static int IsWholeCommand(const unsigned char *In, unsigned int Length, unsigned int Opcode, unsigned int Bytes)
{
    return Length >= Bytes && In[0] == TYPE_COMMAND && Get16(In + 1) == Opcode && PacketBytes(In) == Bytes;
}

static void CommandSent(HCI_WATCH *W, const unsigned char *Packet)
{
    unsigned int Opcode = Get16(Packet + 1);

    RecordCommand(W, Packet);
    if (Opcode == COMMAND_SETUP || Opcode == COMMAND_ACCEPT || Opcode == COMMAND_SETUP_NEW ||
        Opcode == COMMAND_ACCEPT_NEW) {
        W->SetupPending = 1;
        W->HideOpcode = 0;
    }
}

unsigned int HciFromHost(HCI_WATCH *W, const unsigned char *In, unsigned int Length, unsigned char *Out,
                         unsigned int *OutLength)
{
    HCI_FRAMES  *F = &W->FromHost;
    int          Between = F->Count == 0 && !F->Lost;
    int          Ends = 0;
    unsigned int Used = 0;

    Length = Length < HCI_CHUNK_BYTES ? Length : HCI_CHUNK_BYTES;
    if (Between && In[0] == SLEEP_SLEEP && (W->Up || W->SetupPending)) {
        *OutLength = 0;                             // the chip has to stay awake for our voice packets
        return 1;
    }
    while (Used < Length && !Ends && !(Between && Used == 1 && IsSleepByte(In[0]))) {
        Ends = Put(F, In[Used]);
        Used++;
    }
    Copy(Out, In, Used);
    *OutLength = Used;
    if (Ends && F->Data[0] == TYPE_COMMAND) {
        CommandSent(W, F->Data);
    }
    if (!W->ForcePath || !Between) {
        return Used;
    }
    if (IsWholeCommand(In, Used, COMMAND_SETUP, SETUP_BYTES)) {
        ConvertSetup(In, Out);
        *OutLength = SETUP_NEW_BYTES;
        W->HideOpcode = 1;
        Record(W, 0, Out, HCI_RECORD_BYTES, 0);
    } else if (IsWholeCommand(In, Used, COMMAND_SETUP_NEW, SETUP_NEW_BYTES)) {
        DescribeHostSide(Out + 28, In[14]);
        Record(W, 0, Out, HCI_RECORD_BYTES, 0);
    }
    return Used;
}

void HciReset(HCI_WATCH *W)
{
    ResetFrames(&W->FromHost);
    ResetFrames(&W->FromChip);
    W->Taking = 0;
    W->SetupPending = 0;
    W->Up = 0;
    W->HideOpcode = 0;
    W->QueueHead = 0;
    W->QueueTail = 0;
    W->QueueOffset = 0;
}
