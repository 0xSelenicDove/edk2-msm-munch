/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* types - fixed-size integers and bool.  The compiler's own headers clash with the kernel's C runtime headers. */
#pragma once

#ifdef _KERNEL_MODE
typedef unsigned char      uint8_t;
typedef short              int16_t;
typedef int                int32_t;
typedef unsigned short     uint16_t;
typedef unsigned int       uint32_t;
typedef unsigned long long uint64_t;
#ifndef __cplusplus
#define bool   _Bool
#define true   1
#define false  0
#endif
#define UINT32_MAX  0xFFFFFFFFU
#else
#include <stdbool.h>
#include <stdint.h>
#endif
