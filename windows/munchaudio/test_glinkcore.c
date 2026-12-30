/* Host test of glinkcore.c: the test plays the audio processor on the other end of the queues. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "glinkcore.h"

#define DESC   0x100U
#define TX     0x1000U
#define RX     0x6000U
#define QSIZE  0x4000U
#define PEER   7U
#define NAME   "apr_audio_svc"

static uint8_t  mMemory[0x10000] __attribute__((aligned(16)));
static SMEM     mSmem = { mMemory, sizeof(mMemory) };
static GLINK    mGlink;
static uint32_t mKicks, mPackets, mLastLength;
static uint8_t  mLast[GLINK_LARGE_SIZE];

static void Kick(void *Context) { (void)Context; mKicks++; }
static void Packet(void *Context, const uint8_t *Data, uint32_t Length)
{
    (void)Context;
    mPackets++;
    mLastLength = Length;
    memcpy(mLast, Data, Length);
}

static void PeerPut(const void *Data, uint32_t Length)
{
    uint32_t Head = SmemRead32(&mSmem, DESC + 12);

    for (uint32_t I = 0; I < ((Length + 7U) & ~7U); I++) {
        mMemory[RX + (Head + I) % QSIZE] = I < Length ? ((const uint8_t *)Data)[I] : 0;
    }
    SmemWrite32(&mSmem, DESC + 12, (Head + ((Length + 7U) & ~7U)) % QSIZE);
}

static void PeerSay(uint32_t Command, uint32_t Param1, uint32_t Param2, const void *Data, uint32_t Length)
{
    uint8_t  Buffer[0x1100];
    uint32_t Header[2] = { Command | (Param1 << 16), Param2 };

    memcpy(Buffer, Header, 8);
    if (Length != 0) memcpy(Buffer + 8, Data, Length);
    PeerPut(Buffer, 8 + Length);
}

static void PeerData(uint32_t Command, uint32_t Intent, const uint8_t *Data, uint32_t Length, uint32_t Left)
{
    uint8_t  Buffer[0x1100];
    uint32_t Sizes[2] = { Length, Left };

    memcpy(Buffer, Sizes, 8);
    memcpy(Buffer + 8, Data, Length);
    PeerSay(Command, PEER, Intent, Buffer, 8 + Length);
}

// Take one message that the code under test sent.
static uint32_t PeerTake(uint32_t *Param1, uint32_t *Param2, uint8_t *Data)
{
    uint32_t Tail = SmemRead32(&mSmem, DESC), Header[4] = { 0 }, Extra = 0;
    uint8_t *Bytes = (uint8_t *)Header;

    if (Tail == SmemRead32(&mSmem, DESC + 4)) return UINT32_MAX;
    for (uint32_t I = 0; I < 16; I++) Bytes[I] = mMemory[TX + (Tail + I) % QSIZE];
    uint32_t Command = Header[0] & 0xFFFF;
    if (Command == 2) Extra = Header[1];
    if (Command == 5) Extra = 8 * Header[1];
    if (Command == 9) Extra = 8 + Header[2];
    for (uint32_t I = 0; Data != NULL && I < Extra; I++) Data[I] = mMemory[TX + (Tail + 8 + I) % QSIZE];
    SmemWrite32(&mSmem, DESC, (Tail + ((8 + Extra + 7) & ~7U)) % QSIZE);
    *Param1 = Header[0] >> 16;
    *Param2 = Header[1];
    return Command;
}

static void Start(uint32_t QueueStart)
{
    GLINK_OPS Ops = { NULL, Kick, Packet };
    SMEM_ITEM Desc = { DESC, 32 }, Tx = { TX, QSIZE }, Rx = { RX, QSIZE };

    memset(mMemory, 0, sizeof(mMemory));
    for (uint32_t I = 0; I < 4; I++) SmemWrite32(&mSmem, DESC + 4 * I, QueueStart);
    mPackets = 0;
    assert(GlinkStart(&mGlink, &mSmem, &Ops, Desc, Tx, Rx, NAME));
}

static void OpenChannel(uint32_t QueueStart)
{
    uint32_t P1, P2;
    uint8_t  Data[64];

    Start(QueueStart);
    assert(PeerTake(&P1, &P2, NULL) == 0 && P1 == 1 && P2 == 1);
    PeerSay(0, 1, 3, NULL, 0);
    PeerSay(1, 1, 1, NULL, 0);
    PeerSay(2, 3, 6, "other", 6);
    PeerSay(2, PEER, sizeof(NAME), NAME, sizeof(NAME));
    GlinkPoll(&mGlink);
    assert(PeerTake(&P1, &P2, NULL) == 1 && P2 == 1);              // version answer, common features only
    assert(PeerTake(&P1, &P2, NULL) == 4 && P1 == PEER);
    assert(PeerTake(&P1, &P2, Data) == 2 && P1 == 2 && strcmp((char *)Data, NAME) == 0);
    assert(!mGlink.Open && GlinkSend(&mGlink, "x", 1) == GLINK_CLOSED);
    PeerSay(4, 2, 0, NULL, 0);
    GlinkPoll(&mGlink);
    assert(mGlink.Open);
    for (uint32_t I = 0; I < GLINK_INTENTS; I++) {
        uint32_t Pair[2];
        assert(PeerTake(&P1, &P2, Data) == 5 && P1 == 2 && P2 == 1);
        memcpy(Pair, Data, 8);
        assert(Pair[1] == I + 1 && Pair[0] == (I < 8 ? 0x200U : 0x1000U));
    }
    assert(PeerTake(&P1, &P2, NULL) == UINT32_MAX);
}

static void SendsOnlyIntoFreeBuffers(void)
{
    uint32_t P1, P2, Two[4] = { 0x400, 11, 0x100, 12 };
    uint8_t  Data[0x200];

    OpenChannel(0);
    assert(GlinkSend(&mGlink, "hello", 5) == GLINK_WAIT);
    assert(GlinkSend(&mGlink, "hello", 5) == GLINK_WAIT);
    assert(PeerTake(&P1, &P2, NULL) == 7 && P2 == 5);              // asked for a buffer, once
    assert(PeerTake(&P1, &P2, NULL) == UINT32_MAX);
    PeerSay(5, PEER, 2, Two, sizeof(Two));
    GlinkPoll(&mGlink);
    assert(GlinkSend(&mGlink, "hello", 5) == GLINK_SENT);
    assert(PeerTake(&P1, &P2, Data) == 9 && P1 == 2 && P2 == 12 && memcmp(Data + 8, "hello", 5) == 0);
    assert(GlinkSend(&mGlink, "again", 5) == GLINK_SENT);
    assert(PeerTake(&P1, &P2, NULL) == 9 && P2 == 11);
    assert(GlinkSend(&mGlink, "full", 4) == GLINK_WAIT);
    PeerSay(14, PEER, 12, NULL, 0);                                // reusable
    PeerSay(6, PEER, 11, NULL, 0);                                 // gone
    GlinkPoll(&mGlink);
    assert(GlinkSend(&mGlink, "more", 4) == GLINK_SENT);
    assert(PeerTake(&P1, &P2, NULL) == 9 && P2 == 12);
    assert(GlinkSend(&mGlink, "none", 4) == GLINK_WAIT);
}

static void ReceivesAcrossTheEndOfTheQueue(void)
{
    uint32_t P1, P2;
    uint8_t  Data[0x300];

    for (uint32_t I = 0; I < sizeof(Data); I++) Data[I] = (uint8_t)(I * 7U);
    OpenChannel(QSIZE - 0x1C0);
    for (uint32_t Round = 0; Round < 60; Round++) {
        PeerData(9, 9, Data, 0x200, 0x100);
        GlinkPoll(&mGlink);
        assert(mPackets == Round);
        PeerData(12, 9, Data + 0x200, 0x100, 0);
        GlinkPoll(&mGlink);
        assert(mPackets == Round + 1 && mLastLength == 0x300 && memcmp(mLast, Data, 0x300) == 0);
        assert(PeerTake(&P1, &P2, NULL) == 14 && P1 == 2 && P2 == 9);
    }
}

// What playback does all the time: eight blocks on the way, each buffer returned and used again.
static void PlaysForMinutes(void)
{
    uint32_t P1, P2, Pairs[16], Used[8];
    uint8_t  Data[0x200], Block[52], Done[36];

    for (uint32_t I = 0; I < 8; I++) {
        Pairs[2 * I] = 0x100;
        Pairs[2 * I + 1] = 20 + I;
    }
    OpenChannel(QSIZE - 0x40);
    PeerSay(5, PEER, 8, Pairs, sizeof(Pairs));
    GlinkPoll(&mGlink);
    for (uint32_t Round = 0; Round < 3000; Round++) {
        for (uint32_t I = 0; I < 8; I++) {
            memset(Block, (int)(Round + I), sizeof(Block));
            assert(GlinkSend(&mGlink, Block, sizeof(Block)) == GLINK_SENT);
            assert(PeerTake(&P1, &Used[I], Data) == 9 && memcmp(Data + 8, Block, sizeof(Block)) == 0);
        }
        assert(GlinkSend(&mGlink, Block, sizeof(Block)) == GLINK_WAIT);
        for (uint32_t I = 0; I < 8; I++) {
            memset(Done, (int)(Round ^ I), sizeof(Done));
            PeerSay(14, PEER, Used[I], NULL, 0);
            PeerData(9, 1 + I, Done, sizeof(Done), 0);
            GlinkPoll(&mGlink);
            assert(mPackets == 8 * Round + I + 1 && mLastLength == sizeof(Done));
            assert(memcmp(mLast, Done, sizeof(Done)) == 0);
            assert(PeerTake(&P1, &P2, NULL) == 14 && P2 == 1 + I);
        }
    }
    assert(!mGlink.Broken && PeerTake(&P1, &P2, NULL) == UINT32_MAX);
}

static void StopsOnImpossibleInput(void)
{
    uint8_t Data[0x200] = { 0 };

    OpenChannel(0); PeerData(9, 1, Data, 0x200, 8); PeerData(12, 1, Data, 8, 0);   // overflows its buffer
    GlinkPoll(&mGlink); assert(mGlink.Broken && mPackets == 0);
    OpenChannel(0); PeerData(9, 0, Data, 8, 0); GlinkPoll(&mGlink); assert(mGlink.Broken);
    OpenChannel(0); PeerData(9, 13, Data, 8, 0); GlinkPoll(&mGlink); assert(mGlink.Broken);
    OpenChannel(0); PeerSay(5, PEER, 0x20000000U, NULL, 0); GlinkPoll(&mGlink); assert(mGlink.Broken);
    OpenChannel(0); PeerSay(2, 9, 0xFFFFFFFFU, NULL, 0); GlinkPoll(&mGlink); assert(mGlink.Broken);
    OpenChannel(0); SmemWrite32(&mSmem, DESC + 12, QSIZE); GlinkPoll(&mGlink); assert(mGlink.Broken);
    assert(GlinkSend(&mGlink, "x", 1) == GLINK_BROKEN);
}

static void ToleratesHalfAndUnknownMessages(void)
{
    uint32_t P1, P2;

    OpenChannel(0);
    PeerSay(5, PEER, 1, NULL, 0);                                  // the pair itself has not arrived yet
    GlinkPoll(&mGlink);
    assert(!mGlink.Broken && !mGlink.PeerIntents[0].Known);
    uint32_t Pair[2] = { 0x80, 5 };
    PeerPut(Pair, sizeof(Pair));
    PeerSay(99, 0, 0, NULL, 0);
    PeerSay(7, PEER, 0x4000, NULL, 0);
    GlinkPoll(&mGlink);
    assert(mGlink.PeerIntents[0].Known && mGlink.UnknownCommands == 1);
    assert(PeerTake(&P1, &P2, NULL) == 8 && P1 == 2 && P2 == 0);
    PeerSay(3, PEER, 0, NULL, 0);
    GlinkPoll(&mGlink);
    assert(PeerTake(&P1, &P2, NULL) == 11 && P1 == PEER && !mGlink.Open);
}

static void StopsWhenThePeerStopsReading(void)
{
    Start(0);
    for (uint32_t I = 0; I < 4000 && !mGlink.Broken; I++) {
        PeerSay(0, 1, 1, NULL, 0);
        GlinkPoll(&mGlink);
    }
    assert(mGlink.Broken);
}

int main(void)
{
    SendsOnlyIntoFreeBuffers();
    ReceivesAcrossTheEndOfTheQueue();
    PlaysForMinutes();
    StopsOnImpossibleInput();
    ToleratesHalfAndUnknownMessages();
    StopsWhenThePeerStopsReading();
    puts("glinkcore: ok");
    return 0;
}
