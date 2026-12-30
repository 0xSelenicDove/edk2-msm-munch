/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * streamcore - messages that play 48 kHz 16-bit stereo from memory: a stream (ASM), a device in front of the speaker
 * port (ADM) and the route between them.
 */
#pragma once

#include "aprmessage.h"

#define STREAM_MAPPED         0x00010D93U       // answer to StreamMap: the handle
#define STREAM_DEVICE_OPENED  0x00010329U       // answer to StreamOpenDevice: status, device
#define STREAM_WRITE          0x00010DABU
#define STREAM_WRITE_DONE     0x00010D99U       // address (2 words), handle, status; carries the token of the write

APR_MESSAGE StreamMap(uint64_t Address, uint32_t Size);
APR_MESSAGE StreamUnmap(uint32_t Handle);
APR_MESSAGE StreamOpenDevice(void);
APR_MESSAGE StreamCloseDevice(uint32_t Device);
APR_MESSAGE StreamOpen(void);
APR_MESSAGE StreamClose(void);
APR_MESSAGE StreamRoute(uint32_t Device);
APR_MESSAGE StreamFormat(void);
APR_MESSAGE StreamRun(void);
APR_MESSAGE StreamWrite(uint64_t Address, uint32_t Handle, uint32_t Bytes, uint32_t Number);
