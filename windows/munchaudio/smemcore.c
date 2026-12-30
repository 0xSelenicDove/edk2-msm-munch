/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* smemcore - see smemcore.h */
#include "smemcore.h"

#define TOC_SIZE            0x1000U
#define TOC_MAGIC           0x434F5424U     // "$TOC"
#define TOC_VERSION         1U
#define TOC_HEADER_SIZE     32U
#define TOC_ENTRY_SIZE      48U
#define TOC_MAX_ENTRIES     64U

#define PART_MAGIC          0x54525024U     // "$PRT"
#define PART_HEADER_SIZE    32U
#define PART_FREE_UNCACHED  12U
#define ITEM_HEADER_SIZE    16U
#define ITEM_CANARY         0xA5A5U
#define ITEM_ALIGN          8U

typedef struct {
    uint32_t Offset;
    uint32_t Size;
    uint32_t CacheLine;
    uint32_t EndOfUncached;     // relative to the partition
    uint32_t StartOfCached;
} PARTITION;

typedef struct {
    uint16_t Id;
    uint32_t Size;              // including the padding
    uint32_t DataPadding;
    uint32_t HeaderPadding;
} ITEM_HEADER;

uint32_t SmemRead32(const SMEM *Smem, uint32_t Offset)
{
    return *(volatile uint32_t *)(Smem->Base + Offset);
}

void SmemWrite32(const SMEM *Smem, uint32_t Offset, uint32_t Value)
{
    *(volatile uint32_t *)(Smem->Base + Offset) = Value;
}

void SmemRead(const SMEM *Smem, uint32_t Offset, void *Data, uint32_t Length)
{
    uint32_t I;

    for (I = 0; I < Length; I++) {
        ((uint8_t *)Data)[I] = Smem->Base[Offset + I];
    }
}

static bool LoadPartition(const SMEM *Smem, uint32_t Entry, PARTITION *Part)
{
    uint32_t Limit = Smem->Size - TOC_SIZE;

    Part->Offset = SmemRead32(Smem, Entry);
    Part->Size = SmemRead32(Smem, Entry + 4);
    Part->CacheLine = SmemRead32(Smem, Entry + 16);
    if (Part->Offset == 0 || (Part->Offset & 7U) != 0 || Part->Size < PART_HEADER_SIZE || Part->Offset >= Limit ||
        Part->Size > Limit - Part->Offset) {
        return false;
    }
    if (SmemRead32(Smem, Part->Offset) != PART_MAGIC || SmemRead32(Smem, Part->Offset + 8) != Part->Size) {
        return false;
    }
    Part->EndOfUncached = SmemRead32(Smem, Part->Offset + PART_FREE_UNCACHED);
    Part->StartOfCached = SmemRead32(Smem, Part->Offset + 16);
    return Part->EndOfUncached >= PART_HEADER_SIZE && Part->EndOfUncached <= Part->StartOfCached &&
           Part->StartOfCached <= Part->Size;
}

static bool FindPartition(const SMEM *Smem, uint16_t Host0, uint16_t Host1, PARTITION *Part)
{
    uint32_t Toc = Smem->Size - TOC_SIZE;
    uint32_t Count;
    uint32_t I;

    if (SmemRead32(Smem, Toc) != TOC_MAGIC || SmemRead32(Smem, Toc + 4) != TOC_VERSION) {
        return false;
    }
    Count = SmemRead32(Smem, Toc + 8);
    if (Count > TOC_MAX_ENTRIES) {
        return false;
    }
    for (I = 0; I < Count; I++) {
        uint32_t Entry = Toc + TOC_HEADER_SIZE + I * TOC_ENTRY_SIZE;
        uint32_t Hosts = SmemRead32(Smem, Entry + 12);
        uint16_t First = (uint16_t)Hosts;
        uint16_t Second = (uint16_t)(Hosts >> 16);

        if ((First == Host0 && Second == Host1) || (First == Host1 && Second == Host0)) {
            return LoadPartition(Smem, Entry, Part);
        }
    }
    return false;
}

static bool ReadItemHeader(const SMEM *Smem, uint32_t Offset, ITEM_HEADER *Header)
{
    uint32_t Word = SmemRead32(Smem, Offset);
    uint32_t Padding = SmemRead32(Smem, Offset + 8);

    Header->Id = (uint16_t)(Word >> 16);
    Header->Size = SmemRead32(Smem, Offset + 4);
    Header->DataPadding = Padding & 0xFFFFU;
    Header->HeaderPadding = Padding >> 16;
    return (Word & 0xFFFFU) == ITEM_CANARY && Header->DataPadding <= Header->Size && (Header->Size & 7U) == 0 &&
           (Header->HeaderPadding & 7U) == 0;
}

// Items without cache maintenance grow upwards from the partition header.  Returns false if the list is damaged.
static bool FindUncached(const SMEM *Smem, const PARTITION *Part, uint16_t Item, SMEM_ITEM *Found)
{
    uint32_t At = PART_HEADER_SIZE;

    while (At < Part->EndOfUncached) {
        ITEM_HEADER Header;
        uint32_t    Left = Part->EndOfUncached - At;

        if (Left < ITEM_HEADER_SIZE || !ReadItemHeader(Smem, Part->Offset + At, &Header)) {
            return false;
        }
        Left -= ITEM_HEADER_SIZE;
        if (Header.HeaderPadding > Left || Header.Size > Left - Header.HeaderPadding) {
            return false;
        }
        if (Header.Id == Item) {
            Found->Offset = Part->Offset + At + ITEM_HEADER_SIZE + Header.HeaderPadding;
            Found->Size = Header.Size - Header.DataPadding;
            return true;
        }
        At += ITEM_HEADER_SIZE + Header.HeaderPadding + Header.Size;
    }
    return true;
}

// Cached items grow downwards from the end; each header sits in its own cache line above the data.
static void FindCached(const SMEM *Smem, const PARTITION *Part, uint16_t Item, SMEM_ITEM *Found)
{
    uint32_t Step = Part->CacheLine;
    uint32_t End = Part->Size;

    if (Step < ITEM_HEADER_SIZE || Step > 256U || (Step & (Step - 1U)) != 0) {
        return;
    }
    while (End > Part->StartOfCached && End - Part->StartOfCached >= Step) {
        ITEM_HEADER Header;
        uint32_t    At = End - Step;

        if (!ReadItemHeader(Smem, Part->Offset + At, &Header) || Header.Size > At - Part->StartOfCached) {
            return;
        }
        if (Header.Id == Item) {
            Found->Offset = Part->Offset + At - Header.Size;
            Found->Size = Header.Size - Header.DataPadding;
            return;
        }
        End = At - Header.Size;
    }
}

SMEM_ITEM SmemFind(const SMEM *Smem, uint16_t Host0, uint16_t Host1, uint16_t Item)
{
    SMEM_ITEM Found = { 0, 0 };
    PARTITION Part;

    if (!FindPartition(Smem, Host0, Host1, &Part)) {
        return Found;
    }
    if (FindUncached(Smem, &Part, Item, &Found) && Found.Offset == 0) {
        FindCached(Smem, &Part, Item, &Found);
    }
    return Found;
}

SMEM_ITEM SmemCreate(const SMEM *Smem, uint16_t Host0, uint16_t Host1, uint16_t Item, uint32_t Size)
{
    SMEM_ITEM Found = { 0, 0 };
    PARTITION Part;
    uint32_t  Padded = (Size + ITEM_ALIGN - 1U) & ~(ITEM_ALIGN - 1U);
    uint32_t  At;

    if (Size == 0 || Size > Smem->Size || !FindPartition(Smem, Host0, Host1, &Part) ||
        !FindUncached(Smem, &Part, Item, &Found) || Found.Offset != 0) {
        return Found;
    }
    if (Part.StartOfCached - Part.EndOfUncached < ITEM_HEADER_SIZE + Padded) {
        return Found;
    }
    At = Part.Offset + Part.EndOfUncached;
    SmemWrite32(Smem, At, ITEM_CANARY | ((uint32_t)Item << 16));
    SmemWrite32(Smem, At + 4, Padded);
    SmemWrite32(Smem, At + 8, Padded - Size);
    SmemWrite32(Smem, At + 12, 0);
    // The other side may read as soon as the end moves.  SMEM is mapped as device memory, which keeps this order.
    SmemWrite32(Smem, Part.Offset + PART_FREE_UNCACHED, Part.EndOfUncached + ITEM_HEADER_SIZE + Padded);
    Found.Offset = At + ITEM_HEADER_SIZE;
    Found.Size = Size;
    return Found;
}
