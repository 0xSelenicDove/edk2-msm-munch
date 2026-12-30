/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* aprmessage - one command for a service of the audio processor, without the transport header. */
#pragma once

#include "types.h"

#define APR_MESSAGE_WORDS   16U

typedef struct {
    uint32_t Service;
    uint32_t Port;                              // which stream or device of the service; 0 if it has none
    uint32_t Opcode;
    uint32_t Length;                            // bytes
    uint32_t Words[APR_MESSAGE_WORDS];
} APR_MESSAGE;
