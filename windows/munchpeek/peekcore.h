/*
 * munchpeek core - decides what may be read, when, and logs what changed.
 * No Windows calls in here, so test_peekcore.c can run it on any computer.
 */
#pragma once

#ifdef PEEK_HOST_TEST
#include <stdint.h>
typedef uint32_t U32;
typedef uint64_t U64;
#else
#include <ntddk.h>
typedef unsigned int U32;
typedef unsigned __int64 U64;
#endif

typedef enum {
    RegionGcc,        // global clock controller: always powered
    RegionParf,       // PCIe controller wrapper
    RegionRootPort,   // configuration space of the PCIe port
    RegionChip,       // configuration space of the Wi-Fi chip
    RegionSmmu,       // apps SMMU, whole register block
    RegionBar,        // registers of the Wi-Fi chip, after PeekMapBar
    RegionCount
} PEEK_REGION;

typedef struct {
    U32 Different;    // number of 32-bit words that differ from the firmware file
    U32 FirstOffset;  // of the first and the last one
    U32 LastOffset;
    U32 FirstFound;   // what RAM holds there, and what the file has
    U32 FirstExpected;
} PEEK_MEMORY;

// ---- provided by the platform (munchpeek.c or the test)
U32  PeekRead(PEEK_REGION Region, U32 Offset);
int  PeekMapBar(U32 Address);                     // makes RegionBar readable; 0: failed
int  PeekCompareMemory(PEEK_MEMORY *Result);      // 0: could not compare
void PeekLog(const char *Format, ...);
void PeekFlush(void);                             // make the log so far survive a freeze

// ---- the core
#define PEEK_IDLE_US     20000000ULL              // give up if the Wi-Fi driver does not start
#define PEEK_WATCH_US    6500000ULL               // three attempts take about 4.8 s

void PeekStart(U64 NowUs);
int  PeekTick(U64 NowUs);                         // 0: finished
