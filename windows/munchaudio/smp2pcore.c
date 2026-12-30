/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* smp2pcore - see smp2pcore.h.  Layout: Linux drivers/soc/qcom/smp2p.c */
#include "smp2pcore.h"

#include <string.h>

#define MAGIC              0x504D5324U      // "$SMP"
#define VERSION            1U
#define FEATURE_RESTART    1U
#define FLAG_RESTART_DONE  (1U << 0)
#define FLAG_RESTART_ACK   (1U << 1)
#define AT_VERSION         4U
#define AT_HOSTS           8U
#define AT_COUNTS          12U
#define AT_FLAGS           16U
#define AT_ENTRIES         20U
#define ENTRY_SIZE         20U
#define NAME_SIZE          16U
#define MAX_ENTRIES        16U
#define ITEM_SIZE          (AT_ENTRIES + MAX_ENTRIES * ENTRY_SIZE)
#define STOP_REQUEST       1U

static uint32_t Theirs(const SMP2P *Link)
{
    SMEM_ITEM Item = SmemFind(&Link->Smem, SMEM_HOST_APPS, SMEM_HOST_ADSP, SMP2P_ITEM_THEIRS);

    return Item.Offset != 0 && Item.Size >= ITEM_SIZE && SmemRead32(&Link->Smem, Item.Offset) == MAGIC ? Item.Offset : 0;
}

bool Smp2pStart(SMP2P *Link, const SMEM *Smem)
{
    static const char Name[NAME_SIZE] = "master-kernel";
    SMEM_ITEM         Item = SmemCreate(Smem, SMEM_HOST_APPS, SMEM_HOST_ADSP, SMP2P_ITEM_OURS, ITEM_SIZE);
    uint32_t          I;

    memset(Link, 0, sizeof(*Link));
    Link->Smem = *Smem;
    if (Item.Offset == 0 || Item.Size < ITEM_SIZE) {
        return false;
    }
    Link->Ours = Item.Offset;
    for (I = 0; I < ITEM_SIZE; I += 4) {
        SmemWrite32(Smem, Link->Ours + I, 0);
    }
    for (I = 0; I < NAME_SIZE; I += 4) {
        uint32_t Word;

        memcpy(&Word, Name + I, sizeof(Word));
        SmemWrite32(Smem, Link->Ours + AT_ENTRIES + I, Word);
    }
    SmemWrite32(Smem, Link->Ours, MAGIC);
    SmemWrite32(Smem, Link->Ours + AT_HOSTS, SMEM_HOST_APPS | (SMEM_HOST_ADSP << 16));
    SmemWrite32(Smem, Link->Ours + AT_COUNTS, MAX_ENTRIES | (1U << 16));
    // The version makes the item valid, so it comes last.
    SmemWrite32(Smem, Link->Ours + AT_VERSION, VERSION | (FEATURE_RESTART << 8));
    return true;
}

// Offset of the word with the ADSP's state bits; 0 if there is none.
static uint32_t StateWord(const SMP2P *Link)
{
    uint32_t Item = Theirs(Link);
    uint32_t Count;
    uint32_t I;

    if (Item == 0) {
        return 0;
    }
    Count = SmemRead32(&Link->Smem, Item + AT_COUNTS) >> 16;
    for (I = 0; I < Count && I < MAX_ENTRIES; I++) {
        char Name[NAME_SIZE + 1] = { 0 };

        SmemRead(&Link->Smem, Item + AT_ENTRIES + I * ENTRY_SIZE, Name, NAME_SIZE);
        if (strcmp(Name, "slave-kernel") == 0) {
            return Item + AT_ENTRIES + I * ENTRY_SIZE + NAME_SIZE;
        }
    }
    return 0;
}

uint32_t Smp2pState(const SMP2P *Link)
{
    uint32_t Word = StateWord(Link);

    return Word != 0 ? SmemRead32(&Link->Smem, Word) : 0;
}

bool Smp2pIsUp(uint32_t State)
{
    return (State & (ADSP_READY | ADSP_HANDOVER | ADSP_STOPPED | ADSP_CRASHED)) == (ADSP_READY | ADSP_HANDOVER);
}

void Smp2pForget(const SMP2P *Link)
{
    uint32_t Word = StateWord(Link);

    if (Word != 0) {
        SmemWrite32(&Link->Smem, Word, 0);
    }
}

bool Smp2pPoll(SMP2P *Link)
{
    uint32_t Item = Theirs(Link);
    uint32_t Version;
    uint32_t Flags;
    bool     Done;

    if (Item == 0 || Link->Ours == 0) {
        return false;
    }
    if (!Link->Agreed) {
        Version = SmemRead32(&Link->Smem, Item + AT_VERSION);
        if ((Version & 0xFFU) != VERSION) {
            return false;
        }
        Link->Acknowledges = ((Version >> 8) & FEATURE_RESTART) != 0;
        SmemWrite32(&Link->Smem, Link->Ours + AT_VERSION, VERSION | (Link->Acknowledges ? FEATURE_RESTART << 8 : 0));
        Link->Agreed = true;
    }
    Flags = SmemRead32(&Link->Smem, Link->Ours + AT_FLAGS);
    Done = (SmemRead32(&Link->Smem, Item + AT_FLAGS) & FLAG_RESTART_DONE) != 0;
    if (!Link->Acknowledges || Done == ((Flags & FLAG_RESTART_ACK) != 0)) {
        return false;
    }
    SmemWrite32(&Link->Smem, Link->Ours + AT_FLAGS, Flags ^ FLAG_RESTART_ACK);
    return true;
}

void Smp2pRequestStop(const SMP2P *Link)
{
    SmemWrite32(&Link->Smem, Link->Ours + AT_ENTRIES + NAME_SIZE, STOP_REQUEST);
}
