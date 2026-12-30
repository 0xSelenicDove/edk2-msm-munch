/* Host test of ampsetup.c against a simulated amp that rejects anything unsafe */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ampsetup.h"

typedef struct {
    uint16_t Reg[256];
    bool     Clock, BoostStuck, GainStuck, Fault, FaultWhenOn, NoBus;
    uint32_t WritesLeft;                // the bus fails after this many
    uint32_t PausedMs;
} CHIP;

static void Defaults(CHIP *Chip)
{
    memset(Chip->Reg, 0, sizeof(Chip->Reg));
    Chip->Reg[0x00] = 0x0011;           // off, booster selected: the unsafe default must not survive
    Chip->Reg[0x03] = 0x0C74;
    Chip->Reg[0x20] = 0x2890;
    Chip->Reg[0x22] = 0x045C;
    Chip->Reg[0x26] = 0x0010;
    Chip->Reg[0x51] = 0x0080;
    Chip->Reg[0x52] = 0x56DC;
}

static CHIP Fresh(void)
{
    CHIP Chip;

    memset(&Chip, 0, sizeof(Chip));
    Defaults(&Chip);
    Chip.Clock = true;
    Chip.WritesLeft = 1000;
    return Chip;
}

static bool Read(void *C, uint8_t Register, uint16_t *Value)
{
    CHIP *Chip = C;
    bool  Off = (Chip->Reg[0] & 1) != 0;
    bool  On = (Chip->Reg[0] & 8) != 0;

    if (Chip->NoBus) {
        return false;
    }
    *Value = Chip->Reg[Register];
    if (Register == 0x10) {
        *Value = Chip->Fault || (Chip->FaultWhenOn && On) ? 0x001E : 0x0016;
        if (On && (Chip->Reg[0x26] & 0xF) == ((Chip->Reg[0x26] >> 4) & 0xF)) {
            *Value |= 0x40;                                             // both inputs on one slot: seen on munch
        }
    } else if (Register == 0x11) {
        *Value = !Off && Chip->Clock && (Chip->Reg[1] & 4) != 0 ? 0x00C0 : 0;
    }
    return true;
}

static bool Write(void *C, uint8_t Register, uint16_t Value)
{
    static const uint8_t Allowed[] = { 0x00, 0x01, 0x20, 0x21, 0x22, 0x23, 0x26, 0x51, 0x52 };
    CHIP                *Chip = C;

    assert(memchr(Allowed, Register, sizeof(Allowed)) != NULL);
    if (Chip->NoBus || Chip->WritesLeft == 0) {
        return false;
    }
    Chip->WritesLeft--;
    if (Register == 0) {
        assert((Value & 0x10) == 0);                                    // never the booster
        if ((Value & 8) != 0) {
            assert(((Chip->Reg[0x52] >> 5) & 0xFF) <= AMP_GAIN_LIMIT);  // never on with a high gain
            assert((Chip->Reg[0] & 1) == 0 && Chip->Clock);             // never on without a clock
        }
        if ((Value & 2) != 0) {
            Defaults(Chip);
            return true;
        }
        if (Chip->BoostStuck) {
            Value |= 0x10;
        }
    }
    if (Register == 0x52 && Chip->GainStuck) {
        return true;
    }
    Chip->Reg[Register] = Value;
    return true;
}

static void PauseMs(void *C, uint32_t Ms) { ((CHIP *)C)->PausedMs += Ms; }

int main(void)
{
    CHIP       Chip = Fresh();
    AMP_IO     Io = { &Chip, Read, Write, PauseMs };
    AMP_STATUS Status;
    uint32_t   I;

    assert(AmpConfigure(&Io, 1, AMP_GAIN_TEST));
    assert(Chip.Reg[0] == 1 && Chip.Reg[0x20] == 0x0890 && Chip.Reg[0x21] == 0x00F1 && Chip.Reg[0x22] == 0x043C);
    assert(Chip.Reg[0x23] == 1 && Chip.Reg[0x26] == 0x01 && Chip.Reg[0x51] == 0);
    assert(Chip.Reg[0x52] == ((0x56DC & ~0x1FE0) | (45 << 5)));         // the other amp settings stay
    assert(AmpPowerUp(&Io, &Status) && (Chip.Reg[0] & 0x1B) == 8);
    assert(AmpIsHealthy(&Io, &Status) && Status.Alarms == 0x16);
    assert(AmpPowerDown(&Io) && (Chip.Reg[0] & 0x1B) == 1);

    Chip = Fresh();
    assert(AmpConfigure(&Io, 0, AMP_GAIN_TEST) && Chip.Reg[0x26] == 0x10 && AmpPowerUp(&Io, &Status));

    assert(!AmpConfigure(&Io, 2, AMP_GAIN_TEST) && !AmpConfigure(&Io, 0, AMP_GAIN_LIMIT + 1));

    Chip = Fresh();                                                     // not configured: the default gain is refused
    assert(!AmpPowerUp(&Io, &Status) && (Chip.Reg[0] & 9) == 1);
    Chip = Fresh();
    Chip.GainStuck = true;
    assert(!AmpConfigure(&Io, 0, AMP_GAIN_TEST) && !AmpPowerUp(&Io, &Status));
    Chip = Fresh();
    Chip.BoostStuck = true;
    assert(!AmpConfigure(&Io, 0, AMP_GAIN_TEST));

    Chip = Fresh();                                                     // no clock
    assert(AmpConfigure(&Io, 0, AMP_GAIN_TEST));
    Chip.Clock = false;
    assert(!AmpPowerUp(&Io, &Status) && (Chip.Reg[0] & 9) == 1);
    Chip.Clock = Chip.Fault = true;                                     // a fault before the start
    assert(!AmpPowerUp(&Io, &Status) && (Chip.Reg[0] & 9) == 1);
    Chip.Fault = false;
    Chip.FaultWhenOn = true;                                            // too much current as soon as it is on
    assert(!AmpPowerUp(&Io, &Status) && (Chip.Reg[0] & 9) == 1);

    for (I = 0; I < 30; I++) {                                          // the bus fails at any point
        Chip = Fresh();
        Chip.WritesLeft = I;
        if (AmpConfigure(&Io, 0, AMP_GAIN_TEST)) {
            (void)AmpPowerUp(&Io, &Status);
        }
    }
    Chip = Fresh();
    Chip.NoBus = true;
    assert(!AmpConfigure(&Io, 0, AMP_GAIN_TEST) && !AmpPowerUp(&Io, &Status) && !AmpPowerDown(&Io));
    puts("ampsetup: ok");
    return 0;
}
