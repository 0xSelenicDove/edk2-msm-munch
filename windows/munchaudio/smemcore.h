/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * smemcore - find and create items in Qualcomm shared memory (SMEM, partitioned layout version 1).
 *
 * No Windows headers, so test_smemcore.c runs this code on ordinary memory.  Offsets are relative to
 * the start of SMEM.  Everything read from SMEM is written by other processors and is range-checked.
 * Layout: Linux drivers/soc/qcom/smem.c.  Approach: lgs3137's elish-audio (see README.md).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SMEM_HOST_APPS    0U
#define SMEM_HOST_ADSP    2U

typedef struct {
    volatile uint8_t *Base;
    uint32_t          Size;     // the partition table is in the last 4 KB
} SMEM;

typedef struct {
    uint32_t Offset;            // 0: not found
    uint32_t Size;
} SMEM_ITEM;

uint32_t SmemRead32(const SMEM *Smem, uint32_t Offset);
void     SmemWrite32(const SMEM *Smem, uint32_t Offset, uint32_t Value);
void     SmemRead(const SMEM *Smem, uint32_t Offset, void *Data, uint32_t Length);

// Look in the partition that the two hosts share.
SMEM_ITEM SmemFind(const SMEM *Smem, uint16_t Host0, uint16_t Host1, uint16_t Item);

// Create an item in that partition, or return the existing one.  The caller holds the SMEM hardware lock.
SMEM_ITEM SmemCreate(const SMEM *Smem, uint16_t Host0, uint16_t Host1, uint16_t Item, uint32_t Size);
