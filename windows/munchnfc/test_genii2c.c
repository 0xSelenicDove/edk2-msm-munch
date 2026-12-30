/*
 * Tests for genii2c.c against a simulated serial engine and chip.
 * cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o t test_genii2c.c genii2c.c
 */
#include <stdio.h>
#include <string.h>
#include "genii2c.h"

#define CHECK(x) do { mChecks++; if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); mFailed = 1; } } while (0)

static int mFailed, mChecks;

#define FIFO_WORDS    16U
#define CHIP_ADDRESS  0x28U

// The engine moves one byte each time the code pauses, like a slow bus.
typedef struct {
    uint32_t Regs[0x1000 / 4];
    uint64_t Now;
    uint32_t Tx[FIFO_WORDS], Rx[FIFO_WORDS];
    uint32_t TxCount, RxCount;
    uint32_t Shift;                 // word being received; the FIFO only counts complete ones
    uint32_t Irq;
    int      Active, Reading;
    uint32_t Length, Done;
    uint8_t  Wire[2048];            // bytes the chip received
    size_t   WireLength;
    uint8_t  Answer[1024];          // bytes the chip sends
    size_t   AnswerLength, AnswerPos;
    int      NackCount;             // commands to refuse
    int      Hang;                  // no clock: commands never move
    uint32_t Commands, Aborts, TxOverflows, RxUnderflows, MaxTx;
} SIM;

static uint32_t SimRead(void *Context, uint32_t Offset)
{
    SIM     *S = Context;
    uint32_t Word;

    switch (Offset) {
    case 0x040: return S->Active ? 1U : 0U;
    case 0x610: return S->Irq;
    case 0x800: return S->TxCount;
    case 0x804: return S->RxCount;
    case 0x780:
        if (S->RxCount == 0) { S->RxUnderflows++; return 0; }
        Word = S->Rx[0];
        memmove(S->Rx, S->Rx + 1, sizeof(S->Rx) - sizeof(S->Rx[0]));
        S->RxCount--;
        return Word;
    default: return S->Regs[Offset / 4];
    }
}

static void SimWrite(void *Context, uint32_t Offset, uint32_t Value)
{
    SIM *S = Context;

    switch (Offset) {
    case 0x618: S->Irq &= ~Value; return;
    case 0x604:
        if (Value & 2U) { S->Aborts++; if (!S->Hang) { S->Active = 0; S->TxCount = 0; } }
        return;
    case 0x700:
        if (S->TxCount == FIFO_WORDS) { S->TxOverflows++; return; }
        S->Tx[S->TxCount++] = Value;
        if (S->TxCount > S->MaxTx) { S->MaxTx = S->TxCount; }
        return;
    case 0x600:
        S->Commands++;
        if (S->Active) { S->Irq |= 2U; return; }
        CHECK(((Value >> 9) & 0x7FU) == CHIP_ADDRESS);
        S->Reading = (Value >> 27) == 2U;
        CHECK(S->Reading || (Value >> 27) == 1U);
        S->Length = S->Regs[(S->Reading ? 0x270 : 0x26C) / 4];
        S->Done = 0;
        S->Active = 1;
        return;
    default: S->Regs[Offset / 4] = Value; return;
    }
}

static void SimStep(SIM *S)
{
    if (!S->Active || S->Hang) { return; }
    if (S->NackCount > 0) { S->NackCount--; S->Irq |= 1U << 10; S->Active = 0; S->TxCount = 0; return; }
    if (S->Done < S->Length) {
        if (S->Reading) {
            if (S->RxCount == FIFO_WORDS) { return; }           // waits for room
            S->Shift |= (uint32_t)(S->AnswerPos < S->AnswerLength ? S->Answer[S->AnswerPos++] : 0xFF)
                        << (8 * (S->Done % 4));
            if (S->Done % 4 == 3 || S->Done + 1 == S->Length) {
                S->Rx[S->RxCount++] = S->Shift;
                S->Shift = 0;
            }
        } else {
            if (S->TxCount == 0) { return; }                    // waits for data
            S->Wire[S->WireLength++] = (uint8_t)(S->Tx[0] >> (8 * (S->Done % 4)));
            if (S->Done % 4 == 3 || S->Done + 1 == S->Length) {
                memmove(S->Tx, S->Tx + 1, sizeof(S->Tx) - sizeof(S->Tx[0]));
                S->TxCount--;
            }
        }
        S->Done++;
    }
    if (S->Done == S->Length) { S->Irq |= 1U; S->Active = 0; }
}

static uint64_t SimNow(void *Context) { return ((SIM *)Context)->Now; }

static void SimPause(void *Context, uint32_t Us)
{
    SIM *S = Context;

    S->Now += Us ? Us : 1;
    SimStep(S);
}

static SIM     mSim;
static I2C_BUS mBus;

static I2C_RESULT Start(void)
{
    I2C_OPS Ops = { &mSim, SimRead, SimWrite, SimNow, SimPause };

    memset(&mSim, 0, sizeof(mSim));
    mSim.Regs[0x068 / 4] = 0x303;
    mSim.Regs[0xE24 / 4] = 0x20102864;      // 16 words, read on the phone
    return I2cInit(&mBus, &Ops, CHIP_ADDRESS);
}

static void TestInitUsesTheValuesProvenOnThePhone(void)
{
    CHECK(Start() == I2C_OK);
    CHECK(mBus.TxDepth == 16);
    CHECK(mSim.Regs[0x278 / 4] == 0x00A02C1A && mSim.Regs[0x048 / 4] == 0x71);
    CHECK(mSim.Regs[0x260 / 4] == 0x7F8FE && mSim.Regs[0x264 / 4] == 0xFFEFE);
    CHECK((mSim.Regs[0x258 / 4] & 1U) == 0);
    CHECK((mSim.Regs[0x614 / 4] & 0x7FU) == 0x7F && (mSim.Regs[0xE1C / 4] & 0xFU) == 0xF);
}

static void TestInitRefusesAnUnusableEngine(void)
{
    I2C_OPS Ops = { &mSim, SimRead, SimWrite, SimNow, SimPause };

    memset(&mSim, 0, sizeof(mSim));
    mSim.Regs[0x068 / 4] = 0x203;           // UART firmware
    CHECK(I2cInit(&mBus, &Ops, CHIP_ADDRESS) == I2C_WRONG_FIRMWARE);
    mSim.Regs[0x068 / 4] = 0x303;
    mSim.Regs[0x064 / 4] = 1;
    CHECK(I2cInit(&mBus, &Ops, CHIP_ADDRESS) == I2C_FIFO_DISABLED);
    CHECK(mSim.Commands == 0 && mSim.Regs[0x024 / 4] == 0);
}

static void TestInitStopsALeftoverCommand(void)
{
    I2C_OPS Ops = { &mSim, SimRead, SimWrite, SimNow, SimPause };

    (void)Start();
    mSim.Active = 1;
    CHECK(I2cInit(&mBus, &Ops, CHIP_ADDRESS) == I2C_OK);
    CHECK(mSim.Aborts == 1 && !mSim.Active);
}

static void TestWritesOfEveryLengthArriveUnchanged(void)
{
    uint8_t Data[NCI_MAX_PACKET];
    size_t  I, Length;

    for (I = 0; I < sizeof(Data); I++) { Data[I] = (uint8_t)(I * 7 + 1); }
    for (Length = 1; Length <= sizeof(Data); Length++) {
        (void)Start();
        CHECK(I2cWrite(&mBus, Data, Length) == I2C_OK);
        CHECK(mSim.WireLength == Length && memcmp(mSim.Wire, Data, Length) == 0);
        CHECK(mSim.TxOverflows == 0 && mSim.MaxTx <= FIFO_WORDS && mSim.TxCount == 0);
    }
    CHECK(I2cWrite(&mBus, Data, 0) == I2C_BAD_LENGTH);
    CHECK(I2cWrite(&mBus, Data, NCI_MAX_PACKET + 1) == I2C_BAD_LENGTH);
}

static void TestReadsOfEveryLengthArriveUnchanged(void)
{
    uint8_t Data[NCI_MAX_PACKET + 1];
    size_t  I, Length;

    for (Length = 1; Length <= NCI_MAX_PACKET; Length++) {
        (void)Start();
        mSim.AnswerLength = Length;
        for (I = 0; I < Length; I++) { mSim.Answer[I] = (uint8_t)(I * 5 + 3); }
        memset(Data, 0xEE, sizeof(Data));
        CHECK(I2cRead(&mBus, Data, Length) == I2C_OK);
        CHECK(memcmp(Data, mSim.Answer, Length) == 0 && Data[Length] == 0xEE);
        CHECK(mSim.RxUnderflows == 0 && mSim.RxCount == 0);
    }
}

static void TestPacketRead(void)
{
    static const uint8_t Reset[] = { 0x60, 0x00, 0x0A, 0x02, 0x00, 0x20, 0x04, 0x05, 0x01, 0xA4, 0x01, 0x10, 0x60 };
    uint8_t Packet[NCI_MAX_PACKET];
    size_t  Length;

    (void)Start();
    memcpy(mSim.Answer, Reset, sizeof(Reset));
    mSim.AnswerLength = sizeof(Reset);
    CHECK(NciReadPacket(&mBus, Packet, &Length) == I2C_OK);
    CHECK(Length == sizeof(Reset) && memcmp(Packet, Reset, Length) == 0 && mSim.Commands == 2);

    // No payload: no second read.
    (void)Start();
    memcpy(mSim.Answer, "\x40\x00\x00", 3);
    mSim.AnswerLength = 3;
    CHECK(NciReadPacket(&mBus, Packet, &Length) == I2C_OK && Length == 3 && mSim.Commands == 1);

    // The longest packet.
    (void)Start();
    memset(mSim.Answer, 0x5A, sizeof(mSim.Answer));
    mSim.Answer[0] = 0x00; mSim.Answer[1] = 0x00; mSim.Answer[2] = 0xFF;
    mSim.AnswerLength = NCI_MAX_PACKET;
    CHECK(NciReadPacket(&mBus, Packet, &Length) == I2C_OK && Length == NCI_MAX_PACKET);

    // An idle bus reads as ones.
    (void)Start();
    CHECK(NciReadPacket(&mBus, Packet, &Length) == I2C_BAD_PACKET && Length == 0 && mSim.Commands == 1);
}

static void TestSleepingChipIsAskedAgain(void)
{
    static const uint8_t Reset[] = { 0x20, 0x00, 0x01, 0x00 };

    (void)Start();
    mSim.NackCount = 2;
    CHECK(NciWritePacket(&mBus, Reset, sizeof(Reset)) == I2C_OK);
    CHECK(mSim.Commands == 3 && mSim.WireLength == 4 && memcmp(mSim.Wire, Reset, 4) == 0);

    (void)Start();
    mSim.NackCount = 1000;
    CHECK(NciWritePacket(&mBus, Reset, sizeof(Reset)) == I2C_NO_ANSWER);
    CHECK(mSim.Commands < 20);
}

static void TestBadPacketsAreNotSent(void)
{
    static const uint8_t Bad[] = { 0x20, 0x00, 0x05, 0x00 };

    (void)Start();
    CHECK(NciWritePacket(&mBus, Bad, sizeof(Bad)) == I2C_BAD_LENGTH);
    CHECK(NciWritePacket(&mBus, Bad, 2) == I2C_BAD_LENGTH);
    CHECK(mSim.Commands == 0);
}

static void TestStuckEngineEndsInATimeout(void)
{
    static const uint8_t Reset[] = { 0x20, 0x00, 0x01, 0x00 };

    (void)Start();
    mSim.Hang = 1;
    CHECK(NciWritePacket(&mBus, Reset, sizeof(Reset)) == I2C_TIMEOUT);
    CHECK(mSim.Aborts == 1 && mSim.Commands == 1 && mSim.Now < 1000000);

    // It works again once the engine runs.
    mSim.Hang = 0;
    SimWrite(&mSim, 0x604, 2);
    CHECK(NciWritePacket(&mBus, Reset, sizeof(Reset)) == I2C_OK);
}

static void TestLeftoverDataIsNotMistakenForAnAnswer(void)
{
    static const uint8_t Response[] = { 0x40, 0x00, 0x01, 0x00 };
    uint8_t Packet[NCI_MAX_PACKET];
    size_t  Length;

    (void)Start();
    mSim.Rx[0] = 0xDEADBEEF;
    mSim.Rx[1] = 0x12345678;
    mSim.RxCount = 2;
    memcpy(mSim.Answer, Response, sizeof(Response));
    mSim.AnswerLength = sizeof(Response);
    CHECK(NciReadPacket(&mBus, Packet, &Length) == I2C_OK);
    CHECK(Length == sizeof(Response) && memcmp(Packet, Response, sizeof(Response)) == 0);
}

static void TestBusErrorIsReported(void)
{
    static const uint8_t Reset[] = { 0x20, 0x00, 0x01, 0x00 };

    // The engine refuses a second command while one is active.
    (void)Start();
    mSim.Active = 1;
    mSim.Hang = 1;
    CHECK(NciWritePacket(&mBus, Reset, sizeof(Reset)) == I2C_BUS_ERROR);
    CHECK((mBus.LastIrq & 2U) != 0 && mBus.LastStatus == 1);
}

int main(void)
{
    TestLeftoverDataIsNotMistakenForAnAnswer();
    TestBusErrorIsReported();
    TestInitUsesTheValuesProvenOnThePhone();
    TestInitRefusesAnUnusableEngine();
    TestInitStopsALeftoverCommand();
    TestWritesOfEveryLengthArriveUnchanged();
    TestReadsOfEveryLengthArriveUnchanged();
    TestPacketRead();
    TestSleepingChipIsAskedAgain();
    TestBadPacketsAreNotSent();
    TestStuckEngineEndsInATimeout();
    printf("%d checks, %s\n", mChecks, mFailed ? "FAILED" : "all passed");
    return mFailed;
}
