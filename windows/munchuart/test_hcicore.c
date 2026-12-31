/*
 * Tests for hcicore.c.
 * cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o t test_hcicore.c hcicore.c uartcore.c
 */
#include <stdio.h>
#include <string.h>
#include "hcicore.h"

#define CHECK(x) do { mChecks++; if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); mFailed = 1; } } while (0)

static int mFailed, mChecks;
static HCI_WATCH mW;
static UART_RING mRing;

static const unsigned char Setup[21] = { 1, 0x28, 4, 17, 0x05, 0, 0x40, 0x1F, 0, 0, 0x40, 0x1F, 0, 0, 0x0A, 0, 0x60, 0,
                                         1, 0xC8, 3 };
static const unsigned char VoiceUp[20] = { 4, 0x2C, 17, 0, 0x07, 1, 1, 2, 3, 4, 5, 6, 2, 0, 0, 60, 0, 60, 0, 2 };
static const unsigned char VoiceDown[7] = { 4, 5, 4, 0, 0x07, 1, 0x13 };

static void Start(void)
{
    memset(&mW, 0, sizeof(mW));
    HciReset(&mW);
    mRing.Head = mRing.Tail = UART_RING_SIZE - 5;   // so that the ring wraps in every test
}

// Feeds bytes from the chip in pieces; returns what Windows gets.
static unsigned int Chip(const unsigned char *Data, unsigned int Length, unsigned int Piece, unsigned char *Out)
{
    unsigned int Got = 0;

    for (unsigned int I = 0; I < Length; ) {
        unsigned int N = Length - I < Piece ? Length - I : Piece;
        unsigned int Before = RingCount(&mRing);

        for (unsigned int J = 0; J < N; J++) (void)RingPut(&mRing, Data[I + J]);
        CHECK(HciFilterReceived(&mW, &mRing, N) == RingCount(&mRing) - Before);
        Got += RingGet(&mRing, Out + Got, 1000);
        I += N;
    }
    return Got;
}

static unsigned int Host(const unsigned char *Data, unsigned int Length, unsigned char *Out)
{
    unsigned int Got = 0;

    for (unsigned int I = 0; I < Length; ) {
        unsigned int N;

        I += HciFromHost(&mW, Data + I, Length - I, Out + Got, &N);
        Got += N;
    }
    return Got;
}

static unsigned int Voice(unsigned char *P, unsigned int Payload, int Sample)
{
    P[0] = 3; P[1] = 0x07; P[2] = 0x11; P[3] = (unsigned char)Payload;      // status 1: damaged
    for (unsigned int I = 0; I < Payload; I += 2) {
        P[4 + I] = (unsigned char)Sample; P[5 + I] = (unsigned char)((unsigned)Sample >> 8);
    }
    return 4 + Payload;
}

static void TestOrdinaryTrafficIsUntouched(void)
{
    unsigned char In[400], Out[400];
    unsigned int  N = 0;

    In[N++] = 0xFD; In[N++] = 0xFC;
    memcpy(In + N, (unsigned char[]){ 4, 0x0E, 4, 1, 3, 0x0C, 0 }, 7); N += 7;
    memcpy(In + N, (unsigned char[]){ 2, 0xDC, 0x2E, 0x2C, 1 }, 5); N += 5;            // 300 bytes, type bytes inside
    for (int I = 0; I < 300; I++) In[N++] = (unsigned char)(I % 5);
    In[N++] = 0xFE;
    for (unsigned int Piece = 1; Piece < 70; Piece += 7) {
        Start();
        mW.Up = 1;
        CHECK(Chip(In, N, Piece, Out) == N && memcmp(In, Out, N) == 0);
        CHECK(mW.FromChip.Count == 0 && !mW.FromChip.Lost && mW.Voice.Received == 0 && !HciHasNews(&mW));
    }
    Start();
    CHECK(Host(In, N, Out) == N && memcmp(In, Out, N) == 0 && mW.FromHost.Count == 0 && !mW.FromHost.Lost);
}

static void TestNonsensePassesUntilReset(void)
{
    unsigned char In[12] = { 9, 3, 1, 0, 2, 5, 5, 3, 1, 0, 0, 7 }, Out[80];

    Start();
    mW.Up = 1;
    CHECK(Chip(In, 12, 5, Out) == 12 && memcmp(In, Out, 12) == 0 && mW.FromChip.Lost);
    CHECK(Host(In, 12, Out) == 12 && memcmp(In, Out, 12) == 0 && mW.FromHost.Lost);
    CHECK(HciNextVoice(&mW, Out) == 0);
    HciReset(&mW);
    CHECK(!mW.FromChip.Lost && !mW.FromHost.Lost && !mW.Up);
}

static void TestVoiceIsTakenOut(void)
{
    unsigned char In[200], Out[200], P[HCI_PACKET_MAX];
    unsigned int  N;
    HCI_VOICE_COUNT Count;

    for (unsigned int Piece = 1; Piece < 80; Piece += 13) {
        Start();
        CHECK(Host(Setup, 21, Out) == 21 && memcmp(Out, Setup, 21) == 0 && mW.SetupPending);
        CHECK(Chip(VoiceUp, 20, Piece, Out) == 20 && memcmp(Out, VoiceUp, 20) == 0);
        CHECK(mW.Up && mW.Handle == 0x107 && mW.AirMode == 2 && !mW.SetupPending && HciTakeVoice(&mW, P) == 0);
        N = Voice(In, 60, -1000);
        memcpy(In + N, (unsigned char[]){ 4, 0x13, 1, 0 }, 4);
        CHECK(Chip(In, N + 4, Piece, Out) == 4 && Out[0] == 4 && Out[3] == 0);
        CHECK(mW.Voice.Received == 1 && mW.Voice.ReceivedBytes == 60 && mW.Voice.Damaged == 1 && mW.Voice.Peak == 1000);
        CHECK(HciNextVoice(&mW, P) == 0);           // nothing goes back by itself
        CHECK(HciTakeVoice(&mW, P) == 64 && P[0] == 3 && P[1] == 7 && P[2] == 1 && P[3] == 60);
        CHECK(memcmp(P + HCI_VOICE_HEAD_BYTES, In + HCI_VOICE_HEAD_BYTES, 60) == 0 && HciTakeVoice(&mW, P) == 0);
        CHECK(HciQueueVoice(&mW, P, 64) && HciNextVoice(&mW, Out) == 64 && memcmp(Out, P, 64) == 0);
        CHECK(!HciVoiceIsPartlySent(&mW) && HciNextVoice(&mW, P) == 0);
        CHECK(!HciTakeVoiceCount(&mW, &Count));
        CHECK(Chip(VoiceDown, 7, Piece, Out) == 7 && !mW.Up);
        CHECK(HciTakeVoiceCount(&mW, &Count) && Count.Received == 1 && Count.Sent == 1 && Count.Dropped == 0);
        CHECK(!HciTakeVoiceCount(&mW, &Count));
        CHECK(Chip(In, N, Piece, Out) == N);        // no link: not ours
    }
}

static void TestVoiceThatNobodyTakes(void)
{
    unsigned char In[200], Out[200], P[HCI_PACKET_MAX];
    unsigned int  N;

    Start();
    (void)Chip(VoiceUp, 20, 20, Out);
    for (int I = 0; I < 10; I++) {
        N = Voice(In, 60, I);
        CHECK(Chip(In, N, 64, Out) == 0);
    }
    CHECK(mW.Voice.Received == 10 && mW.Voice.Dropped == 2);
    for (int I = 0; I < 8; I++) CHECK(HciTakeVoice(&mW, P) == 64 && P[4] == I);        // in order
    (void)Chip(In, N, 64, Out);
    (void)Chip(VoiceDown, 7, 7, Out);
    CHECK(HciTakeVoice(&mW, P) == 0);               // the end of the link clears the rest
    (void)Chip(VoiceUp, 20, 20, Out);
    (void)Chip(In, N, 64, Out);
    HciReset(&mW);
    CHECK(HciTakeVoice(&mW, P) == 0);
}

static void TestLongVoiceIsSentInPiecesBetweenPackets(void)
{
    unsigned char In[260], Out[80], P[64];
    unsigned int  N = Voice(In, 120, 2);

    Start();
    (void)Chip(VoiceUp, 20, 20, Out);
    CHECK(HciQueueVoice(&mW, In, N));
    CHECK(Host(Setup, 5, Out) == 5 && HciNextVoice(&mW, P) == 0);           // Windows is inside a packet
    CHECK(Host(Setup + 5, 16, Out) == 16);
    CHECK(HciNextVoice(&mW, P) == 64 && HciVoiceIsPartlySent(&mW) && memcmp(P, In, 64) == 0);
    for (int I = 0; I < 7; I++) CHECK(HciQueueVoice(&mW, In, N));
    CHECK(!HciQueueVoice(&mW, In, N) && mW.Voice.Dropped == 1);
    (void)Chip(VoiceDown, 7, 7, Out);                                       // only the open packet is finished
    CHECK(HciNextVoice(&mW, P) == 60 && memcmp(P, In + 64, 60) == 0 && !HciVoiceIsPartlySent(&mW));
    CHECK(HciNextVoice(&mW, P) == 0 && !HciQueueVoice(&mW, In, N));
}

static void TestSleepIsHiddenDuringVoice(void)
{
    unsigned char Out[80];
    unsigned int  N;

    Start();
    CHECK(Host((unsigned char[]){ 0xFE }, 1, Out) == 1);
    (void)Chip(VoiceUp, 20, 20, Out);
    CHECK(HciFromHost(&mW, (unsigned char[]){ 0xFE }, 1, Out, &N) == 1 && N == 0);
    CHECK(Host((unsigned char[]){ 0xFD }, 1, Out) == 1 && Out[0] == 0xFD);
}

static void TestVoiceIsSentToTheSerialPort(void)
{
    // What Windows sent on the phone: path 1 is the audio hardware, path 0 the serial port.
    static const unsigned char Theirs[63] = {
        1, 0x3D, 4, 59, 1, 0, 0x40, 0x1F, 0, 0, 0x40, 0x1F, 0, 0, 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 60, 0, 60, 0,
        0x80, 0x3E, 0, 0, 0x80, 0x3E, 0, 0, 4, 0, 0, 0, 0, 4, 0, 0, 0, 0, 16, 0, 16, 0, 2, 2, 0, 0, 1, 1, 16, 16,
        0x0C, 0, 0x80, 3, 2 };
    unsigned char Ours[63], Out[80], Refused[20];
    HCI_RECORD    R;

    memcpy(Ours, Theirs, 63);
    Ours[54] = Ours[55] = Ours[56] = Ours[57] = 0;
    Start();
    CHECK(Host(Theirs, 63, Out) == 63 && memcmp(Out, Ours, 63) == 0 && mW.SetupPending);
    CHECK(HciTakeRecord(&mW, &R) && R.Data[54] == 1 && HciTakeRecord(&mW, &R) && R.Data[54] == 0);
    memcpy(Refused, VoiceUp, 20);
    Refused[3] = 0x0D;
    CHECK(Chip(Refused, 20, 20, Out) == 20 && !mW.Up && !mW.SetupPending);
    CHECK(HciTakeRecord(&mW, &R) && R.FromChip && R.Length == 20 && memcmp(R.Data + 6, "\0\0\0\0\0\0", 6) == 0);
}

static void TestRecordsHideAddressesAndVendorData(void)
{
    unsigned char Accept[25] = { 1, 0x29, 4, 21, 9, 9, 9, 9, 9, 9, 0x40 }, Vendor[8] = { 1, 0x0B, 0xFC, 4, 1, 2, 3, 4 };
    unsigned char Download[8] = { 1, 0, 0xFC, 4, 1, 2, 3, 4 }, Out[80];
    HCI_RECORD    R;

    Start();
    (void)Host(Accept, 25, Out);
    CHECK(HciTakeRecord(&mW, &R) && R.Length == 25 && R.Data[4] == 0 && R.Data[9] == 0 && R.Data[10] == 0x40);
    (void)Host(Vendor, 8, Out);
    CHECK(HciTakeRecord(&mW, &R) && R.Length == 8 && R.Data[1] == 0x0B && R.Data[4] == 0 && R.Data[7] == 0);
    (void)Host(Download, 8, Out);
    CHECK(!HciHasNews(&mW));
    for (int I = 0; I < 20; I++) (void)Host(Vendor, 8, Out);
    CHECK(mW.RecordsLost == 4);
}

int main(void)
{
    TestOrdinaryTrafficIsUntouched();
    TestNonsensePassesUntilReset();
    TestVoiceIsTakenOut();
    TestVoiceThatNobodyTakes();
    TestLongVoiceIsSentInPiecesBetweenPackets();
    TestSleepIsHiddenDuringVoice();
    TestVoiceIsSentToTheSerialPort();
    TestRecordsHideAddressesAndVendorData();
    printf("%d checks, %s\n", mChecks, mFailed ? "FAILED" : "ok");
    return mFailed;
}
