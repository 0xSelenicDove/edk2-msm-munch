/*
 * powercore - what munchpower remembers and decides, without any Windows calls, so it can be tested on any computer.
 */
#ifndef POWERCORE_H
#define POWERCORE_H

// Not stdint.h: that header does not build cleanly in a kernel driver.
typedef unsigned int U32;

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
    U32 Version;
    U32 Size;
    U32 ExitCount;                           // how often the device was told to turn off
    U32 EntryCount;                          // how often it was told to turn on
    U32 PendingAction;                       // of the last turn-off, until the device is turned on again
    U32 PrepareCount;                        // "hibernation image is being prepared" calls
    U32 PowerOffCount;                       // "about to power off" calls
    U32 PowerOffAction;                      // PendingAction at the last of those calls
    U32 PowerOffDecision;                    // what a driver that acts would have done
    U32 PowerOffIrql;
} POWER_RECORD;

void           PowerInit(POWER_RECORD *Record);
POWER_DECISION PowerDecide(U32 Action);
void           PowerDeviceOff(POWER_RECORD *Record, U32 Action);
void           PowerDeviceOn(POWER_RECORD *Record);
void           PowerPrepare(POWER_RECORD *Record);
POWER_DECISION PowerAboutToTurnOff(POWER_RECORD *Record, U32 Irql);

#endif
