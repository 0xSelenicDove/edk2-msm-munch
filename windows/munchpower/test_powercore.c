#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "powercore.h"

static void NewRecordIsRecognizableAndEmpty(void)
{
    POWER_RECORD Record;

    memset(&Record, 0xAA, sizeof(Record));
    PowerInit(&Record);
    assert(memcmp(Record.Signature, "MUNCHPWR", 8) == 0);
    assert(Record.Version == POWER_RECORD_VERSION && Record.Size == 48 && sizeof(Record) == 48);
    assert(Record.PendingAction == POWER_ACTION_NOT_SEEN && Record.PowerOffAction == POWER_ACTION_NOT_SEEN);
    assert(Record.ExitCount == 0 && Record.PowerOffCount == 0 && Record.PowerOffDecision == DecisionNone);
}

static void EachActionLeadsToTheRightDecision(void)
{
    assert(PowerDecide(3) == DecisionPowerOff);   // hibernate, also used by Fast Startup
    assert(PowerDecide(4) == DecisionPowerOff);
    assert(PowerDecide(5) == DecisionRestart);
    assert(PowerDecide(6) == DecisionPowerOff);
}

static void UnexpectedActionsAreLeftToWindows(void)
{
    static const uint32_t Others[] = { 0, 1, 2, 7, 8, 1000, POWER_ACTION_NOT_SEEN };
    unsigned I;

    for (I = 0; I < sizeof(Others) / sizeof(Others[0]); I++) {
        assert(PowerDecide(Others[I]) == DecisionNone);
    }
}

static void RestartIsRecorded(void)
{
    POWER_RECORD Record;

    PowerInit(&Record);
    PowerDeviceOn(&Record);
    PowerDeviceOff(&Record, ActionShutdownReset);
    assert(PowerAboutToTurnOff(&Record, 15) == DecisionRestart);
    assert(Record.PowerOffCount == 1 && Record.PowerOffAction == 5 && Record.PowerOffIrql == 15);
    assert(Record.PowerOffDecision == DecisionRestart && Record.PrepareCount == 0);
}

static void ResumingForgetsTheOldAction(void)
{
    POWER_RECORD Record;

    PowerInit(&Record);
    PowerDeviceOn(&Record);
    PowerDeviceOff(&Record, ActionHibernate);
    PowerPrepare(&Record);
    PowerDeviceOn(&Record);                       // resumed, or hibernating was called off
    assert(Record.PendingAction == POWER_ACTION_NOT_SEEN && Record.PrepareCount == 1);
    assert(PowerAboutToTurnOff(&Record, 0) == DecisionNone);
    assert(Record.EntryCount == 2 && Record.ExitCount == 1);
}

int main(void)
{
    NewRecordIsRecognizableAndEmpty();
    EachActionLeadsToTheRightDecision();
    UnexpectedActionsAreLeftToWindows();
    RestartIsRecorded();
    ResumingForgetsTheOldAction();
    puts("powercore: all tests passed");
    return 0;
}
