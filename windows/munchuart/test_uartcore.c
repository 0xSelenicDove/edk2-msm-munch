/*
 * Tests for uartcore.c.
 * cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -o t test_uartcore.c uartcore.c
 */
#include <stdio.h>
#include <string.h>
#include "uartcore.h"

#define CHECK(x) do { mChecks++; if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); mFailed = 1; } } while (0)

static int mFailed, mChecks;

static void TestClockIsTheOneProvenInFirmware(void)
{
    UART_CLOCK_PLAN P;

    CHECK(UartPlanClock(115200, &P));
    CHECK(P.RcgCfg == 0x2000 && P.RcgM == 0x30 && P.RcgN == 0xFFB2 && P.RcgD == 0xFF82);
    CHECK(P.ClockHz == 7372800 && P.Divider == 4 && P.ActualBaud == 115200);
}

static void TestFastRates(void)
{
    UART_CLOCK_PLAN P;

    CHECK(UartPlanClock(3000000, &P));
    CHECK(P.ClockHz == 48000000 && P.Divider == 1 && P.ActualBaud == 3000000);
    CHECK(P.RcgCfg == 0x2601 && P.RcgM == 4 && P.RcgN == 0xFFEA && P.RcgD == 0xFFE6);
    CHECK(UartPlanClock(2000000, &P) && P.ActualBaud == 2000000);
    CHECK(UartPlanClock(1000000, &P) && P.ActualBaud == 1000000);
    CHECK(UartPlanClock(921600, &P) && P.ActualBaud == 921600);
    CHECK(UartPlanClock(4000000, &P) && P.ActualBaud == 4000000);
    CHECK(UartPlanClock(9600, &P) && P.ActualBaud == 9600);
}

static void TestImpossibleRatesAreRefused(void)
{
    UART_CLOCK_PLAN P;

    CHECK(!UartPlanClock(0, &P));
    CHECK(!UartPlanClock(8000000, &P));
    CHECK(!UartPlanClock(3500000, &P));
    CHECK(!UartPlanClock(50, &P));
    CHECK(!UartPlanClock(0xFFFFFFFFU, &P));
}

static void TestRing(void)
{
    static UART_RING Ring;
    unsigned char    Out[100];
    unsigned int     I, J, Next = 0, Expected = 0;

    RingReset(&Ring);
    CHECK(RingCount(&Ring) == 0 && RingGet(&Ring, Out, sizeof(Out)) == 0);

    // Many times around, also over the wrap of the free-running counters.
    Ring.Head = Ring.Tail = 0xFFFFFFFFU - 1000U;
    for (I = 0; I < 2000; I++) {
        for (J = 0; J < 77; J++) {
            CHECK(RingPut(&Ring, (unsigned char)Next++));
        }
        CHECK(RingGet(&Ring, Out, sizeof(Out)) == 77);
        for (J = 0; J < 77; J++) {
            CHECK(Out[J] == (unsigned char)Expected++);
        }
    }

    // Full: refuses the byte and keeps what it has.
    RingReset(&Ring);
    for (I = 0; I < UART_RING_SIZE; I++) {
        CHECK(RingPut(&Ring, (unsigned char)I));
    }
    CHECK(RingSpace(&Ring) == 0 && !RingPut(&Ring, 0xEE));
    CHECK(RingGet(&Ring, Out, 1) == 1 && Out[0] == 0);
    CHECK(RingSpace(&Ring) == 1 && RingCount(&Ring) == UART_RING_SIZE - 1);
}

static void TestPackWord(void)
{
    static const unsigned char Reset[] = { 0x01, 0x03, 0x0C, 0x00, 0xAA };

    CHECK(UartPackWord(Reset, 4) == 0x000C0301);
    CHECK(UartPackWord(Reset, 5) == 0x000C0301);
    CHECK(UartPackWord(Reset + 3, 2) == 0xAA00);
    CHECK(UartPackWord(Reset, 0) == 0);
}

static void TestFlow(void)
{
    UART_FLOW F;

    CHECK(UartFlowFromHandflow(0x08, 0x80, &F) && F.UseCts && F.Rts == UartRtsAutomatic);   // as the Bluetooth driver sets it
    CHECK(UartFlowFromHandflow(0x00, 0x40, &F) && !F.UseCts && F.Rts == UartRtsReady);
    CHECK(UartFlowFromHandflow(0x01, 0x00, &F) && !F.UseCts && F.Rts == UartRtsNotReady);
    CHECK(!UartFlowFromHandflow(0x00, 0xC0, &F));       // transmit toggle
    CHECK(!UartFlowFromHandflow(0x00, 0x03, &F));       // Xon/Xoff
    CHECK(!UartFlowFromHandflow(0x10, 0x80, &F));       // DSR handshake
}

static void TestReport(void)
{
    UART_REPORT  R;
    unsigned int Lines = 0;
    unsigned int I;

    UartReportReset(&R);
    CHECK(!UartReportDue(&R, 0, 0));
    CHECK(!UartReportDue(&R, 0, UART_REPORT_FIRST_BYTES - 1));
    CHECK(UartReportDue(&R, 0, UART_REPORT_FIRST_BYTES));
    CHECK(!UartReportDue(&R, 0, UART_REPORT_FIRST_BYTES + 1));          // once per step
    CHECK(UartReportDue(&R, 1, UART_REPORT_FIRST_BYTES + 1));           // a new error
    CHECK(!UartReportDue(&R, 1, UART_REPORT_FIRST_BYTES + 1));          // the same error
    CHECK(UartReportDue(&R, 1, 100 * UART_REPORT_FIRST_BYTES));         // several steps at once: one line
    CHECK(!UartReportDue(&R, 1, 100 * UART_REPORT_FIRST_BYTES));

    UartReportReset(&R);
    for (I = 1; I <= 1000; I++) {
        Lines += UartReportDue(&R, I, 0) ? 1U : 0U;
    }
    CHECK(Lines == UART_REPORT_MAX_ERRORS + 5);                         // then at 40, 80, 160, 320, 640
    CHECK(!UartReportDue(&R, 1279, 0));
    CHECK(UartReportDue(&R, 1280, 0));                                  // late errors still show
    CHECK(UartReportDue(&R, 1280, UART_REPORT_FIRST_BYTES));            // the amount is still reported

    UartReportReset(&R);
    CHECK(UartReportDue(&R, 0, 0xFFFFFFFFU));                           // ends, although the next step overflows
    CHECK(!UartReportDue(&R, 0, 0xFFFFFFFFU));
    CHECK(!UartReportDue(&R, 0, 5));                                    // the byte counter wrapped around
}

int main(void)
{
    TestClockIsTheOneProvenInFirmware();
    TestFastRates();
    TestImpossibleRatesAreRefused();
    TestRing();
    TestPackWord();
    TestFlow();
    TestReport();
    printf("%d checks, %s\n", mChecks, mFailed ? "FAILED" : "all passed");
    return mFailed;
}
