/*
 * munchload core - the firmware download of MunchPcieSelfTest.c, done inside Windows.
 * No Windows calls in here, so test_loadcore.c can run it on any computer.
 */
#pragma once

#ifdef LOAD_HOST_TEST
#include <stdint.h>
typedef uint32_t U32;
typedef uint64_t U64;
#else
#include <ntddk.h>
typedef unsigned int U32;
typedef unsigned __int64 U64;
#endif

typedef enum {
    RegionGcc,        // global clock controller: always powered, only the PCIe resets are written
    RegionRootPort,   // configuration space of the PCIe port
    RegionChip,       // configuration space of the Wi-Fi chip
    RegionSmmu,       // apps SMMU, only the fault status of the chip is written
    RegionPins,       // pin controller
    RegionRsc,        // mailboxes of the power controller
    RegionArbiter,    // PMIC arbiter: which channel belongs to what, read only
    RegionObserver,   // PMIC arbiter: channels for reading
    RegionParf,       // wrapper and PHY of the PCIe controller, for switching the chip off and on
    RegionBar,        // registers of the Wi-Fi chip, after LoadMapBar
    RegionCount
} LOAD_REGION;

typedef enum {
    BufferUncached,
    BufferCached,
    BufferCount
} LOAD_BUFFER;

#define LOAD_BUFFER_SIZE  0x80000U                // filled from the firmware file, as in the firmware self-test

// ---- provided by the platform (munchload.c or the test)
U32  LoadRead(LOAD_REGION Region, U32 Offset);
void LoadWrite(LOAD_REGION Region, U32 Offset, U32 Value);
int  LoadMapBar(U32 Address);                     // makes RegionBar usable; 0: failed
U64  LoadFillBuffer(LOAD_BUFFER Buffer);          // copies the image, returns its physical address; 0: failed
U32  LoadCheckBuffer(LOAD_BUFFER Buffer);         // number of 32-bit words that differ from the image
void LoadSleepMs(U32 Ms);                         // at least that long, lets other threads run
void LoadStallUs(U32 Us);                         // busy wait
U64  LoadNowUs(void);
void LoadLog(const char *Format, ...);
int  LoadCycleAllowed(void);                      // 1: switching the chip off and on works on this phone
void LoadFlush(void);                             // make the log so far survive a freeze

// ---- the core
int LoadRun(void);                                // 0: the chip may still use the buffers, do not free them
