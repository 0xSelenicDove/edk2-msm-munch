/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* ampbus - the two pins that lead to the speaker amps, used as an I2C bus. */
#pragma once

#include "platform.h"
#include "ampcore.h"

bool AmpBusOpen(void);
void AmpBusClose(void);                 // gives the pins back as they were; also after a failed open

// Context: pointer to the amp's address (UCHAR).
bool AmpBusRead(void *Context, uint8_t Register, uint16_t *Value);
bool AmpBusWrite(void *Context, uint8_t Register, uint16_t Value);
void AmpBusPauseMs(void *Context, uint32_t Ms);
