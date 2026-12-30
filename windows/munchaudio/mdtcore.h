/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* mdtcore - read the header file (.mdt) of a Qualcomm firmware image: which .bNN file goes where. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MDT_MAX_SEGMENTS  32U

typedef struct {
    uint32_t FileIndex;         // NN in .bNN
    uint32_t Offset;            // from the start of the processor's memory
    uint32_t FileSize;
    uint32_t MemorySize;
} MDT_SEGMENT;

typedef struct {
    uint32_t    Count;
    uint32_t    ImageSize;      // rounded up to pages
    MDT_SEGMENT Segments[MDT_MAX_SEGMENTS];
} MDT_IMAGE;

// False if the file is damaged or the image does not fit in the processor's memory.
bool MdtParse(const uint8_t *File, uint32_t Length, uint32_t MemoryBase, uint32_t MemorySize, MDT_IMAGE *Image);
