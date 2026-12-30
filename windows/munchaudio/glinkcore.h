/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * glinkcore - one packet channel over Qualcomm's G-Link in shared memory, polled.
 *
 * No Windows headers: test_glinkcore.c plays the other processor.  The caller serialises all calls.
 * Protocol: Linux drivers/rpmsg/qcom_glink_native.c and qcom_glink_smem.c.
 */
#pragma once

#include "smemcore.h"

#define GLINK_NAME_MAX       32U
#define GLINK_SMALL_INTENTS  8U
#define GLINK_SMALL_SIZE     0x200U
#define GLINK_LARGE_INTENTS  4U
#define GLINK_LARGE_SIZE     0x1000U
#define GLINK_INTENTS        (GLINK_SMALL_INTENTS + GLINK_LARGE_INTENTS)
#define GLINK_PEER_INTENTS   64U

typedef enum {
    GLINK_SENT = 0,
    GLINK_CLOSED,       // the channel is not open
    GLINK_WAIT,         // no room or no free buffer on the other side: poll and try again
    GLINK_BROKEN        // the other side wrote something impossible
} GLINK_RESULT;

typedef struct {
    void  *Context;
    void (*Kick)(void *Context);                                            // ring the other side's doorbell
    void (*Packet)(void *Context, const uint8_t *Data, uint32_t Length);    // called from GlinkPoll
} GLINK_OPS;

typedef struct {
    uint32_t Id;
    uint32_t Size;
    bool     Known;
    bool     InUse;
} GLINK_PEER_INTENT;

typedef struct {
    SMEM              Smem;
    GLINK_OPS         Ops;
    SMEM_ITEM         Descriptor;
    SMEM_ITEM         Tx;
    SMEM_ITEM         Rx;
    const char       *Name;
    uint32_t          Features;
    uint32_t          PeerId;
    bool              OpenSent;
    bool              OpenAcked;
    bool              Open;
    bool              Broken;
    bool              IntentAsked;
    uint32_t          UnknownCommands;
    GLINK_PEER_INTENT PeerIntents[GLINK_PEER_INTENTS];
    uint32_t          Filled[GLINK_INTENTS];
    uint8_t           Small[GLINK_SMALL_INTENTS][GLINK_SMALL_SIZE];
    uint8_t           Large[GLINK_LARGE_INTENTS][GLINK_LARGE_SIZE];
} GLINK;

// Start talking.  The channel opens when the other side opens one with the same name.
bool GlinkStart(GLINK *Glink, const SMEM *Smem, const GLINK_OPS *Ops, SMEM_ITEM Descriptor, SMEM_ITEM Tx, SMEM_ITEM Rx,
                const char *Name);

// Handle everything that has arrived.
void GlinkPoll(GLINK *Glink);

GLINK_RESULT GlinkSend(GLINK *Glink, const void *Data, uint32_t Length);
