/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* glinkcore - see glinkcore.h */
#include "glinkcore.h"

#include <string.h>

#define CMD_VERSION         0U
#define CMD_VERSION_ACK     1U
#define CMD_OPEN            2U
#define CMD_CLOSE           3U
#define CMD_OPEN_ACK        4U
#define CMD_INTENT          5U
#define CMD_RX_DONE         6U
#define CMD_INTENT_REQ      7U
#define CMD_INTENT_REQ_ACK  8U
#define CMD_DATA            9U
#define CMD_CLOSE_ACK       11U
#define CMD_DATA_CONT       12U
#define CMD_READ_NOTIFY     13U
#define CMD_RX_DONE_REUSE   14U

#define GLINK_VERSION_1     1U
#define FEATURE_REUSE       1U
#define OUR_CHANNEL         2U

#define DESCRIPTOR_SIZE     32U
#define AT_TX_TAIL          0U
#define AT_TX_HEAD          4U
#define AT_RX_TAIL          8U
#define AT_RX_HEAD          12U
#define TX_RESERVE          16U         // keep head and tail apart, as Linux does
#define HEADER_SIZE         8U
#define DATA_HEADER_SIZE    16U
#define PADDED(Length)      (((Length) + 7U) & ~7U)

typedef struct {
    uint32_t Command;
    uint32_t Param1;
    uint32_t Param2;
} MESSAGE;

static uint8_t *IntentBuffer(GLINK *Glink, uint32_t I)
{
    return I < GLINK_SMALL_INTENTS ? Glink->Small[I] : Glink->Large[I - GLINK_SMALL_INTENTS];
}

static uint32_t IntentSize(uint32_t I)
{
    return I < GLINK_SMALL_INTENTS ? GLINK_SMALL_SIZE : GLINK_LARGE_SIZE;
}

static uint32_t Index(GLINK *Glink, uint32_t At, uint32_t QueueSize)
{
    uint32_t Value = SmemRead32(&Glink->Smem, Glink->Descriptor.Offset + At);

    if (Value >= QueueSize) {
        Glink->Broken = true;
        return 0;
    }
    return Value;
}

static uint32_t Waiting(GLINK *Glink)
{
    uint32_t Head = Index(Glink, AT_RX_HEAD, Glink->Rx.Size);
    uint32_t Tail = Index(Glink, AT_RX_TAIL, Glink->Rx.Size);

    if (Glink->Broken) {
        return 0;
    }
    return Head >= Tail ? Head - Tail : Glink->Rx.Size - Tail + Head;
}

static void Peek(GLINK *Glink, uint32_t Skip, void *Data, uint32_t Length)
{
    uint32_t At = (Index(Glink, AT_RX_TAIL, Glink->Rx.Size) + Skip) % Glink->Rx.Size;
    uint32_t First = Glink->Rx.Size - At;

    if (First > Length) {
        First = Length;
    }
    SmemRead(&Glink->Smem, Glink->Rx.Offset + At, Data, First);
    SmemRead(&Glink->Smem, Glink->Rx.Offset, (uint8_t *)Data + First, Length - First);
}

static void Advance(GLINK *Glink, uint32_t Length)
{
    uint32_t Tail = Index(Glink, AT_RX_TAIL, Glink->Rx.Size);

    SmemWrite32(&Glink->Smem, Glink->Descriptor.Offset + AT_RX_TAIL, (Tail + Length) % Glink->Rx.Size);
}

static uint32_t Room(GLINK *Glink)
{
    uint32_t Head = Index(Glink, AT_TX_HEAD, Glink->Tx.Size);
    uint32_t Tail = Index(Glink, AT_TX_TAIL, Glink->Tx.Size);
    uint32_t Free;

    if (Glink->Broken) {
        return 0;
    }
    Free = Tail <= Head ? Glink->Tx.Size - Head + Tail : Tail - Head;
    return Free <= TX_RESERVE ? 0 : Free - TX_RESERVE;
}

static bool Write(GLINK *Glink, const uint32_t *Header, uint32_t HeaderLength, const uint8_t *Data, uint32_t Length)
{
    uint32_t Total = PADDED(HeaderLength + Length);
    uint32_t Head;
    uint32_t I;

    if (Room(Glink) < Total) {
        return false;
    }
    Head = Index(Glink, AT_TX_HEAD, Glink->Tx.Size);
    for (I = 0; I < Total; I++) {
        uint8_t Byte = 0;

        if (I < HeaderLength) {
            Byte = (uint8_t)(Header[I / 4U] >> (8U * (I % 4U)));
        } else if (I - HeaderLength < Length) {
            Byte = Data[I - HeaderLength];
        }
        Glink->Smem.Base[Glink->Tx.Offset + (Head + I) % Glink->Tx.Size] = Byte;
    }
    SmemWrite32(&Glink->Smem, Glink->Descriptor.Offset + AT_TX_HEAD, (Head + Total) % Glink->Tx.Size);
    Glink->Ops.Kick(Glink->Ops.Context);
    return true;
}

// Control messages are few and small.  If one does not fit, the link has stopped working.
static void Say(GLINK *Glink, uint32_t Command, uint32_t Param1, uint32_t Param2, const void *Data, uint32_t Length)
{
    uint32_t Header[2];

    Header[0] = Command | (Param1 << 16);
    Header[1] = Param2;
    if (!Write(Glink, Header, sizeof(Header), Data, Length)) {
        Glink->Broken = true;
    }
}

static void SendOpen(GLINK *Glink)
{
    char     Name[GLINK_NAME_MAX] = { 0 };
    uint32_t Length = (uint32_t)strlen(Glink->Name) + 1U;

    memcpy(Name, Glink->Name, Length);
    Say(Glink, CMD_OPEN, OUR_CHANNEL, Length, Name, Length);
    Glink->OpenSent = true;
}

static void OfferIntents(GLINK *Glink)
{
    uint32_t I;

    for (I = 0; I < GLINK_INTENTS; I++) {
        uint32_t Pair[2];

        Pair[0] = IntentSize(I);
        Pair[1] = I + 1U;
        Glink->Filled[I] = 0;
        Say(Glink, CMD_INTENT, OUR_CHANNEL, 1, Pair, sizeof(Pair));
    }
}

static void HandleOpen(GLINK *Glink, const MESSAGE *Message)
{
    char     Name[GLINK_NAME_MAX] = { 0 };
    uint32_t Length = Message->Param2;

    Peek(Glink, HEADER_SIZE, Name, Length < GLINK_NAME_MAX ? Length : GLINK_NAME_MAX - 1U);
    if (strcmp(Name, Glink->Name) != 0 || Glink->PeerId != 0) {
        return;                                     // the other services are not used here
    }
    Glink->PeerId = Message->Param1;
    Say(Glink, CMD_OPEN_ACK, Glink->PeerId, 0, NULL, 0);
    if (!Glink->OpenSent) {
        SendOpen(Glink);
    }
}

static void AddPeerIntent(GLINK *Glink, uint32_t Size, uint32_t Id)
{
    GLINK_PEER_INTENT *Free = NULL;
    uint32_t           I;

    for (I = 0; I < GLINK_PEER_INTENTS; I++) {
        GLINK_PEER_INTENT *Intent = &Glink->PeerIntents[I];

        if (Intent->Known && Intent->Id == Id) {
            Free = Intent;
            break;
        }
        if (!Intent->Known && Free == NULL) {
            Free = Intent;
        }
    }
    if (Free != NULL) {
        Free->Id = Id;
        Free->Size = Size;
        Free->Known = true;
        Free->InUse = false;
        Glink->IntentAsked = false;
    }
}

static void HandleIntents(GLINK *Glink, const MESSAGE *Message)
{
    uint32_t I;

    if (Message->Param1 != Glink->PeerId) {
        return;
    }
    for (I = 0; I < Message->Param2; I++) {
        uint32_t Pair[2];

        Peek(Glink, HEADER_SIZE + I * 8U, Pair, sizeof(Pair));
        AddPeerIntent(Glink, Pair[0], Pair[1]);
    }
}

static void HandleDone(GLINK *Glink, const MESSAGE *Message)
{
    uint32_t I;

    if (Message->Param1 != Glink->PeerId) {
        return;
    }
    for (I = 0; I < GLINK_PEER_INTENTS; I++) {
        if (Glink->PeerIntents[I].Known && Glink->PeerIntents[I].Id == Message->Param2) {
            Glink->PeerIntents[I].InUse = false;
            Glink->PeerIntents[I].Known = Message->Command == CMD_RX_DONE_REUSE;
        }
    }
}

static void HandleData(GLINK *Glink, const MESSAGE *Message, uint32_t Chunk, uint32_t Left)
{
    uint32_t I = Message->Param2 - 1U;
    uint32_t Length;

    if (Message->Param1 != Glink->PeerId) {
        return;
    }
    if (I >= GLINK_INTENTS || Chunk > IntentSize(I) - Glink->Filled[I]) {
        Glink->Broken = true;
        return;
    }
    Peek(Glink, DATA_HEADER_SIZE, IntentBuffer(Glink, I) + Glink->Filled[I], Chunk);
    Glink->Filled[I] += Chunk;
    if (Left != 0) {
        return;
    }
    Length = Glink->Filled[I];
    Glink->Filled[I] = 0;
    Glink->Ops.Packet(Glink->Ops.Context, IntentBuffer(Glink, I), Length);
    Say(Glink, CMD_RX_DONE_REUSE, OUR_CHANNEL, Message->Param2, NULL, 0);
}

static void HandleClose(GLINK *Glink, const MESSAGE *Message)
{
    Say(Glink, CMD_CLOSE_ACK, Message->Param1, 0, NULL, 0);
    if (Message->Param1 == Glink->PeerId) {
        Glink->Open = false;
        Glink->PeerId = 0;
    }
}

static void Handle(GLINK *Glink, const MESSAGE *Message, const uint32_t *DataSizes)
{
    switch (Message->Command) {
    case CMD_VERSION:
        Glink->Features &= Message->Param2;
        Say(Glink, CMD_VERSION_ACK, GLINK_VERSION_1, Glink->Features, NULL, 0);
        break;
    case CMD_VERSION_ACK:
        Glink->Features &= Message->Param2;
        break;
    case CMD_OPEN:
        HandleOpen(Glink, Message);
        break;
    case CMD_OPEN_ACK:
        Glink->OpenAcked = Glink->OpenAcked || Message->Param1 == OUR_CHANNEL;
        break;
    case CMD_INTENT:
        HandleIntents(Glink, Message);
        break;
    case CMD_RX_DONE:
    case CMD_RX_DONE_REUSE:
        HandleDone(Glink, Message);
        break;
    case CMD_INTENT_REQ:
        // All buffers are offered when the channel opens; there are no more.
        Say(Glink, CMD_INTENT_REQ_ACK, OUR_CHANNEL, 0, NULL, 0);
        break;
    case CMD_INTENT_REQ_ACK:
        break;                                      // the buffer itself arrives as CMD_INTENT
    case CMD_DATA:
    case CMD_DATA_CONT:
        HandleData(Glink, Message, DataSizes[0], DataSizes[1]);
        break;
    case CMD_READ_NOTIFY:
        Glink->Ops.Kick(Glink->Ops.Context);
        break;
    case CMD_CLOSE:
        HandleClose(Glink, Message);
        break;
    default:
        Glink->UnknownCommands++;
        break;
    }
}

// Length of the message at the tail; 0 if it has not arrived completely.
static uint32_t MessageLength(GLINK *Glink, uint32_t Available, MESSAGE *Message, uint32_t *DataSizes)
{
    uint32_t Header[2];
    uint64_t Length = HEADER_SIZE;

    if (Available < HEADER_SIZE) {
        return 0;
    }
    Peek(Glink, 0, Header, sizeof(Header));
    Message->Command = Header[0] & 0xFFFFU;
    Message->Param1 = Header[0] >> 16;
    Message->Param2 = Header[1];
    if (Message->Command == CMD_OPEN) {
        Length += Message->Param2;
    } else if (Message->Command == CMD_INTENT) {
        Length += 8ULL * Message->Param2;
    } else if (Message->Command == CMD_DATA || Message->Command == CMD_DATA_CONT) {
        if (Available < DATA_HEADER_SIZE) {
            return 0;
        }
        Peek(Glink, HEADER_SIZE, DataSizes, 2U * sizeof(uint32_t));
        Length = (uint64_t)DATA_HEADER_SIZE + DataSizes[0];
    }
    Length = (Length + 7U) & ~7ULL;
    if (Length >= Glink->Rx.Size) {
        Glink->Broken = true;
        return 0;
    }
    return Length <= Available ? (uint32_t)Length : 0;
}

bool GlinkStart(GLINK *Glink, const SMEM *Smem, const GLINK_OPS *Ops, SMEM_ITEM Descriptor, SMEM_ITEM Tx, SMEM_ITEM Rx,
                const char *Name)
{
    memset(Glink, 0, sizeof(*Glink));
    Glink->Smem = *Smem;
    Glink->Ops = *Ops;
    Glink->Descriptor = Descriptor;
    Glink->Tx = Tx;
    Glink->Rx = Rx;
    Glink->Name = Name;
    Glink->Features = FEATURE_REUSE;
    if (Descriptor.Offset == 0 || Descriptor.Size != DESCRIPTOR_SIZE || Tx.Offset == 0 || Rx.Offset == 0 ||
        Tx.Size < GLINK_SMALL_SIZE || Rx.Size < GLINK_SMALL_SIZE || (Tx.Size & 7U) != 0 || (Rx.Size & 7U) != 0 ||
        strlen(Name) >= GLINK_NAME_MAX) {
        Glink->Broken = true;
        return false;
    }
    Say(Glink, CMD_VERSION, GLINK_VERSION_1, Glink->Features, NULL, 0);
    return !Glink->Broken;
}

void GlinkPoll(GLINK *Glink)
{
    while (!Glink->Broken) {
        MESSAGE  Message = { 0 };
        uint32_t DataSizes[2] = { 0, 0 };
        uint32_t Length = MessageLength(Glink, Waiting(Glink), &Message, DataSizes);

        if (Length == 0) {
            return;
        }
        Handle(Glink, &Message, DataSizes);
        if (Glink->Broken) {
            return;                                 // leave the message in place for the log
        }
        Advance(Glink, Length);
        if (!Glink->Open && Glink->PeerId != 0 && Glink->OpenAcked) {
            Glink->Open = true;
            OfferIntents(Glink);
        }
    }
}

// Take the smallest free buffer on the other side that is large enough.
static GLINK_PEER_INTENT *PickIntent(GLINK *Glink, uint32_t Length, bool *Exists)
{
    GLINK_PEER_INTENT *Best = NULL;
    uint32_t           I;

    *Exists = false;
    for (I = 0; I < GLINK_PEER_INTENTS; I++) {
        GLINK_PEER_INTENT *Intent = &Glink->PeerIntents[I];

        if (!Intent->Known || Intent->Size < Length) {
            continue;
        }
        *Exists = true;
        if (!Intent->InUse && (Best == NULL || Intent->Size < Best->Size)) {
            Best = Intent;
        }
    }
    return Best;
}

GLINK_RESULT GlinkSend(GLINK *Glink, const void *Data, uint32_t Length)
{
    GLINK_PEER_INTENT *Intent;
    uint32_t           Header[4];
    bool               Exists;

    if (Glink->Broken) {
        return GLINK_BROKEN;
    }
    if (!Glink->Open) {
        return GLINK_CLOSED;
    }
    Intent = PickIntent(Glink, Length, &Exists);
    if (Intent == NULL) {
        if (!Exists && !Glink->IntentAsked) {
            Glink->IntentAsked = true;
            Say(Glink, CMD_INTENT_REQ, OUR_CHANNEL, Length, NULL, 0);
        }
        return Glink->Broken ? GLINK_BROKEN : GLINK_WAIT;
    }
    Header[0] = CMD_DATA | (OUR_CHANNEL << 16);
    Header[1] = Intent->Id;
    Header[2] = Length;
    Header[3] = 0;
    if (!Write(Glink, Header, sizeof(Header), Data, Length)) {
        return Glink->Broken ? GLINK_BROKEN : GLINK_WAIT;
    }
    Intent->InUse = true;
    return GLINK_SENT;
}
