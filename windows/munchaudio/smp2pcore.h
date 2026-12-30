/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* smp2pcore - the state bits that Windows and the ADSP show each other in shared memory. */
#pragma once

#include "smemcore.h"

#define SMP2P_ITEM_OURS    429U
#define SMP2P_ITEM_THEIRS  443U

#define ADSP_CRASHED       (1U << 0)
#define ADSP_READY         (1U << 1)
#define ADSP_HANDOVER      (1U << 2)        // it now votes for its own supplies
#define ADSP_STOPPED       (1U << 3)

typedef struct {
    SMEM     Smem;
    uint32_t Ours;                          // offset of our item
    bool     Agreed;
    bool     Acknowledges;                  // both sides use the restart handshake
} SMP2P;

// Create our item.  The caller holds the SMEM lock.
bool Smp2pStart(SMP2P *Link, const SMEM *Smem);

// The ADSP's state bits; 0 while it has not published any.
uint32_t Smp2pState(const SMP2P *Link);

// Both signals are needed, and they can come in any order.
bool Smp2pIsUp(uint32_t State);

// Answer the ADSP's handshake.  True if its doorbell has to be rung.
bool Smp2pPoll(SMP2P *Link);

void Smp2pRequestStop(const SMP2P *Link);

// Forget the state bits of an ADSP that is switched off.  Otherwise the next start would take them for its own.
void Smp2pForget(const SMP2P *Link);
