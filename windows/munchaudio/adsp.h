/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* adsp - start the audio processor and exchange APR packets with its services.  One caller at a time. */
#pragma once

#include "platform.h"

#define APR_SERVICE_CORE  3U
#define APR_REPLY_WORDS   64U

typedef struct {
    ULONG Opcode;
    ULONG Length;                       // bytes of payload that arrived
    ULONG Words[APR_REPLY_WORDS];
} APR_REPLY;

// Folder: NT path that holds adsp.mdt and adsp.bNN.  Call AdspStop afterwards, also after a failure.
bool AdspStart(PCWSTR Folder);
void AdspStop(void);

// Send a command and wait for its answer.
bool AdspCommand(UCHAR Service, ULONG Opcode, const void *Payload, ULONG Length, ULONG TimeoutMs, APR_REPLY *Reply);
