/*
 * powercore - what munchpower remembers and decides, without any Windows calls, so it can be tested on any computer.
 */
#ifndef POWERCORE_H
#define POWERCORE_H

#include <stdint.h>

#define POWER_RECORD_SIGNATURE "MUNCHPWR"
#define POWER_RECORD_VERSION   1
#define POWER_ACTION_NOT_SEEN  0xFFFFFFFFu

// The values of the Windows type POWER_ACTION that matter here.
enum {
    ActionHibernate     = 3,
    ActionShutdown      = 4,
    ActionShutdownReset = 5,
    ActionShutdownOff   = 6,
};

typedef enum {
    DecisionNone     = 0,                         // leave it to Windows
    DecisionPowerOff = 1,
    DecisionRestart  = 2,
} POWER_DECISION;

// Ends up in the crash dump as it is: only 32-bit fields after the signature, so there is no padding.
typedef struct {
    char     Signature[8];
    uint32_t Version;
    uint32_t Size;
    uint32_t ExitCount;                           // how often the device was told to turn off
    uint32_t EntryCount;                          // how often it was told to turn on
    uint32_t PendingAction;                       // of the last turn-off, until the device is turned on again
    uint32_t PrepareCount;                        // "hibernation image is being prepared" calls
    uint32_t PowerOffCount;                       // "about to power off" calls
    uint32_t PowerOffAction;                      // PendingAction at the last of those calls
    uint32_t PowerOffDecision;                    // what a driver that acts would have done
    uint32_t PowerOffIrql;
} POWER_RECORD;

void           PowerInit(POWER_RECORD *Record);
POWER_DECISION PowerDecide(uint32_t Action);
void           PowerDeviceOff(POWER_RECORD *Record, uint32_t Action);
void           PowerDeviceOn(POWER_RECORD *Record);
void           PowerPrepare(POWER_RECORD *Record);
POWER_DECISION PowerAboutToTurnOff(POWER_RECORD *Record, uint32_t Irql);

#endif
