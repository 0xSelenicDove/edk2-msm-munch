/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* mdtcore - see mdtcore.h.  Rules: Linux drivers/soc/qcom/mdt_loader.c */
#include "mdtcore.h"

#define ELF_HEADER_SIZE     52U
#define PROGRAM_HEADER_SIZE 32U
#define PROGRAM_LOAD        1U
#define FLAG_TYPE_MASK      (7U << 24)
#define FLAG_TYPE_HASH      (2U << 24)
#define FLAG_RELOCATABLE    (1U << 27)
#define PAGE_MASK_4K        0xFFFU

static uint32_t Read32(const uint8_t *Data)
{
    return (uint32_t)Data[0] | ((uint32_t)Data[1] << 8) | ((uint32_t)Data[2] << 16) | ((uint32_t)Data[3] << 24);
}

static bool IsLoaded(const uint8_t *Header)
{
    return Read32(Header) == PROGRAM_LOAD && (Read32(Header + 24) & FLAG_TYPE_MASK) != FLAG_TYPE_HASH &&
           Read32(Header + 20) != 0;
}

static uint32_t ImageBase(const uint8_t *Headers, uint32_t Count, uint32_t MemoryBase)
{
    uint32_t Lowest = UINT32_MAX;
    bool     Relocatable = false;
    uint32_t I;

    for (I = 0; I < Count; I++) {
        const uint8_t *Header = Headers + I * PROGRAM_HEADER_SIZE;

        if (!IsLoaded(Header)) {
            continue;
        }
        Relocatable = Relocatable || (Read32(Header + 24) & FLAG_RELOCATABLE) != 0;
        if (Read32(Header + 12) < Lowest) {
            Lowest = Read32(Header + 12);
        }
    }
    return Relocatable ? Lowest : MemoryBase;
}

bool MdtParse(const uint8_t *File, uint32_t Length, uint32_t MemoryBase, uint32_t MemorySize, MDT_IMAGE *Image)
{
    const uint8_t *Headers = File + ELF_HEADER_SIZE;
    uint32_t       Count;
    uint32_t       Base;
    uint32_t       End = 0;
    uint32_t       I;

    Image->Count = 0;
    Image->ImageSize = 0;
    // ELF, 32 bit, little endian; program headers right after the ELF header
    if (Length < ELF_HEADER_SIZE || Read32(File) != 0x464C457FU || File[4] != 1 || File[5] != 1 ||
        Read32(File + 28) != ELF_HEADER_SIZE) {
        return false;
    }
    Count = (uint32_t)File[44] | ((uint32_t)File[45] << 8);
    if (Count > MDT_MAX_SEGMENTS || Length - ELF_HEADER_SIZE < Count * PROGRAM_HEADER_SIZE) {
        return false;
    }
    Base = ImageBase(Headers, Count, MemoryBase);
    for (I = 0; I < Count; I++) {
        const uint8_t *Header = Headers + I * PROGRAM_HEADER_SIZE;
        MDT_SEGMENT   *Segment = &Image->Segments[Image->Count];
        uint32_t       Address = Read32(Header + 12);

        if (!IsLoaded(Header)) {
            continue;
        }
        Segment->FileIndex = I;
        Segment->FileSize = Read32(Header + 16);
        Segment->MemorySize = Read32(Header + 20);
        if (Address < Base || Address - Base >= MemorySize || Segment->MemorySize > MemorySize - (Address - Base) ||
            Segment->FileSize > Segment->MemorySize) {
            return false;
        }
        Segment->Offset = Address - Base;
        if (Segment->Offset + Segment->MemorySize > End) {
            End = Segment->Offset + Segment->MemorySize;
        }
        Image->Count++;
    }
    Image->ImageSize = (End + PAGE_MASK_4K) & ~PAGE_MASK_4K;
    return Image->Count != 0 && Image->ImageSize <= MemorySize;
}
