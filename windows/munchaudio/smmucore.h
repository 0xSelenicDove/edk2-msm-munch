/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * smmucore - let one device through the memory protection unit (apps SMMU) without address translation.
 *
 * The device can then reach all memory below 4 GB, so only for a device whose program we trust.  Nothing that another
 * device uses is changed, and SmmuRestore puts the entry back.
 */
#pragma once

#include "types.h"

#define SMMU_REGISTERS  0x00100000U

typedef struct {
    void *Context;
    uint32_t (*Read)(void *Context, uint32_t Offset);
    void (*Write)(void *Context, uint32_t Offset, uint32_t Value);
} SMMU_IO;

typedef struct {
    bool     Changed;                   // false: the device already passes, nothing to put back
    uint32_t Entry;
    uint32_t OldMatch;
    uint32_t OldRoute;
    uint32_t BankOffset;                // 0: not known
} SMMU_PASS;

typedef struct {
    uint32_t Status;                    // 0: no fault
    uint32_t AddressLow;
    uint32_t AddressHigh;
    uint32_t Syndrome;
    uint32_t GlobalStatus;              // of streams without an entry
    uint32_t GlobalStream;
} SMMU_FAULT;

bool       SmmuAllow(const SMMU_IO *Io, uint32_t Stream, SMMU_PASS *Pass);
void       SmmuRestore(const SMMU_IO *Io, const SMMU_PASS *Pass);
SMMU_FAULT SmmuFault(const SMMU_IO *Io, const SMMU_PASS *Pass);
