/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * adsp - start the audio processor and exchange APR packets with its services.
 *
 * Several threads may send and poll at the same time.  Start and stop only when nobody else does.
 */
#pragma once

#include "platform.h"
#include "aprmessage.h"

#define APR_REPLY_WORDS   64U

typedef struct {
    ULONG Opcode;
    ULONG Length;                       // bytes of payload that arrived
    ULONG Words[APR_REPLY_WORDS];
} APR_REPLY;

// Folder: NT path that holds adsp.mdt and adsp.bNN.  Call AdspStop afterwards, also after a failure.
bool AdspStart(PCWSTR Folder);
void AdspStop(void);
// After AdspStart: the services need a moment.
bool AdspWaitForServices(void);

// Send a command and wait for its answer.
bool AdspCommand(const APR_MESSAGE *Message, ULONG TimeoutMs, APR_REPLY *Reply);
// The same with a log line.  Wanted: opcode of the expected answer, 0 for a plain "done".  Reply may be NULL.
bool AdspRequest(PCSTR Name, APR_MESSAGE Message, ULONG Wanted, APR_REPLY *Reply);

// Commands that are answered later: AdspPost sends, AdspPoll hands the answers to the stream's listener.  Any thread
// that polls may call it.  AdspListen returns when the old listener is not running any more.
typedef enum { ADSP_PLAY, ADSP_RECORD, ADSP_STREAMS } ADSP_STREAM;
typedef void ADSP_LISTENER(ULONG Number, const APR_REPLY *Reply);
void AdspListen(ADSP_STREAM Stream, ADSP_LISTENER *Listener);
bool AdspPost(ADSP_STREAM Stream, const APR_MESSAGE *Message, ULONG Number);     // Number: up to 0xFFFF
bool AdspPoll(void);                    // false if the connection is broken
