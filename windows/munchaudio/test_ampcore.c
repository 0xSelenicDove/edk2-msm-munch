/* Host test of ampcore.c against a simulated amp that decodes the bus itself */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ampcore.h"

typedef struct {
    bool     HostClock, HostData, ChipData, LastClock, LastData;
    bool     StuckData, StuckClock;
    uint32_t Stretch;                   // reads of the clock that still show low after a rise
    uint32_t StretchLeft;
    int      Bits;
    uint8_t  Shift;
    int      Bytes;                     // since the last start
    bool     Selected, Reading, Acknowledge;
    uint8_t  Register;
    uint8_t  Written[8];
    int      WrittenCount, Starts, Stops;
} BUS;

static bool DataLine(const BUS *Bus) { return Bus->HostData && Bus->ChipData && !Bus->StuckData; }

static uint8_t ReadData(const BUS *Bus, int Index)
{
    assert(Bus->Register == AMP_REVISION);
    return Index == 0 ? 0x0C : 0x74;
}

static void Update(BUS *Bus)
{
    bool Clock = Bus->HostClock && !Bus->StuckClock;
    bool Data = DataLine(Bus);

    if (Clock && Bus->LastClock && Data != Bus->LastData) {
        if (!Data) {
            Bus->Starts++;
            Bus->Bits = 0;
            Bus->Bytes = 0;
            Bus->Selected = false;
        } else {
            Bus->Stops++;
            Bus->Selected = false;
        }
        Bus->Reading = false;
        Bus->ChipData = true;
    } else if (Clock && !Bus->LastClock) {
        if (Bus->Bits < 8) {
            Bus->Shift = (uint8_t)((Bus->Shift << 1) | (Data ? 1 : 0));
        } else {
            Bus->Acknowledge = !Data;
        }
        Bus->Bits++;
    } else if (!Clock && Bus->LastClock) {
        if (Bus->Bits == 8 && !Bus->Reading) {                          // a whole byte from the host
            if (Bus->Bytes == 0) {
                Bus->Selected = (Bus->Shift >> 1) == AMP_TOP;
            } else if (Bus->Selected) {
                Bus->Register = Bus->Shift;
                Bus->Written[Bus->WrittenCount++] = Bus->Shift;
            }
            Bus->ChipData = !Bus->Selected;
        } else if (Bus->Bits == 8) {
            Bus->ChipData = true;                                       // the host acknowledges
        } else if (Bus->Bits == 9) {
            if (Bus->Bytes == 0 && Bus->Selected && (Bus->Shift & 1) != 0) {
                Bus->Reading = true;
                Bus->Bytes = 0;
            } else {
                if (Bus->Reading && !Bus->Acknowledge) {
                    Bus->Reading = false;
                }
                Bus->Bytes++;
            }
            Bus->Bits = 0;
            Bus->ChipData = true;
        }
        if (Bus->Reading && Bus->Bits < 8) {
            Bus->ChipData = ((ReadData(Bus, Bus->Bytes) >> (7 - Bus->Bits)) & 1) != 0;
        }
    }
    Bus->LastClock = Clock;
    Bus->LastData = DataLine(Bus);
}

static void SetClock(void *C, bool Released)
{
    BUS *Bus = C;

    if (Released && !Bus->HostClock) {
        Bus->StretchLeft = Bus->Stretch;
    }
    Bus->HostClock = Released;
    Update(Bus);
}
static void SetData(void *C, bool Released) { ((BUS *)C)->HostData = Released; Update(C); }
static bool Data(void *C) { return DataLine(C); }
static void Pause(void *C) { (void)C; }
static bool Clock(void *C)
{
    BUS *Bus = C;

    if (Bus->StretchLeft > 0) {
        Bus->StretchLeft--;
        return false;
    }
    return Bus->HostClock && !Bus->StuckClock;
}

static BUS Idle(void)
{
    BUS Bus;

    memset(&Bus, 0, sizeof(Bus));
    Bus.HostClock = Bus.HostData = Bus.ChipData = Bus.LastClock = Bus.LastData = true;
    return Bus;
}

int main(void)
{
    BUS      Bus = Idle();
    AMP_PINS Pins = { &Bus, SetClock, SetData, Clock, Data, Pause };
    uint16_t Value;

    assert(AmpRead(&Pins, AMP_TOP, AMP_REVISION, &Value) == AMP_OK && Value == 0x0C74);
    assert(Bus.Starts == 2 && Bus.Stops == 1 && Bus.HostClock && Bus.HostData);
    assert(Bus.WrittenCount == 1 && Bus.Written[0] == AMP_REVISION);    // only the register number is ever written

    assert(AmpRead(&Pins, AMP_BOTTOM, AMP_REVISION, &Value) == AMP_NO_ANSWER && Value == 0);
    assert(Bus.HostClock && Bus.HostData && Bus.Stops == 2);

    Bus = Idle();
    Bus.Stretch = 5;
    assert(AmpRead(&Pins, AMP_TOP, AMP_REVISION, &Value) == AMP_OK && Value == 0x0C74);

    Bus = Idle();
    Bus.StuckData = true;
    assert(AmpRead(&Pins, AMP_TOP, AMP_REVISION, &Value) == AMP_BUS_STUCK && Value == 0);
    Bus = Idle();
    Bus.StuckClock = true;
    assert(AmpRead(&Pins, AMP_TOP, AMP_REVISION, &Value) == AMP_BUS_STUCK && Value == 0);
    assert(Bus.HostClock && Bus.HostData);

    Bus = Idle();
    assert(AmpWrite(&Pins, AMP_TOP, 0x52, 0xA55A) == AMP_OK && Bus.Starts == 1 && Bus.Stops == 1);
    assert(Bus.WrittenCount == 3 && Bus.Written[0] == 0x52 && Bus.Written[1] == 0xA5 && Bus.Written[2] == 0x5A);
    assert(AmpWrite(&Pins, AMP_BOTTOM, 0x52, 1) == AMP_NO_ANSWER && Bus.WrittenCount == 3);
    puts("ampcore: ok");
    return 0;
}
