#include "powercore.h"

void PowerInit(POWER_RECORD *Record)
{
    static const char Signature[] = POWER_RECORD_SIGNATURE;
    POWER_RECORD      Empty = { 0 };
    unsigned          I;

    for (I = 0; I < sizeof(Empty.Signature); I++) {
        Empty.Signature[I] = Signature[I];
    }
    Empty.Version = POWER_RECORD_VERSION;
    Empty.Size = sizeof(Empty);
    Empty.PendingAction = POWER_ACTION_NOT_SEEN;
    Empty.PowerOffAction = POWER_ACTION_NOT_SEEN;
    *Record = Empty;
}

POWER_DECISION PowerDecide(uint32_t Action)
{
    switch (Action) {
    case ActionHibernate:
    case ActionShutdown:
    case ActionShutdownOff:
        return DecisionPowerOff;
    case ActionShutdownReset:
        return DecisionRestart;
    default:
        return DecisionNone;                      // anything unexpected is left to Windows
    }
}

void PowerDeviceOff(POWER_RECORD *Record, uint32_t Action)
{
    Record->ExitCount++;
    Record->PendingAction = Action;
}

// Also runs after resuming, when the record comes back from the hibernation image.
void PowerDeviceOn(POWER_RECORD *Record)
{
    Record->EntryCount++;
    Record->PendingAction = POWER_ACTION_NOT_SEEN;
}

void PowerPrepare(POWER_RECORD *Record)
{
    Record->PrepareCount++;
}

POWER_DECISION PowerAboutToTurnOff(POWER_RECORD *Record, uint32_t Irql)
{
    POWER_DECISION Decision = PowerDecide(Record->PendingAction);

    Record->PowerOffCount++;
    Record->PowerOffAction = Record->PendingAction;
    Record->PowerOffDecision = (uint32_t)Decision;
    Record->PowerOffIrql = Irql;
    return Decision;
}
