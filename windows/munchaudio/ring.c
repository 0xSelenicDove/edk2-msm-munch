/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* ring - see ring.h */
#include "ring.h"

const PLAY_FORMAT RingBuiltInFormat = { PLAY_RATE, PLAY_CHANNELS, RING_BLOCK_FRAMES };

static ULONG64 Now(void)
{
    ULONG64 Counter;

    return KeQueryInterruptTimePrecise(&Counter);
}

void RingInit(RING *Ring, const PLAY_FORMAT *Format)
{
    RtlZeroMemory(Ring, sizeof(*Ring));
    Ring->Format = Format;
    KeInitializeSpinLock(&Ring->Lock);
}

void RingAttach(RING *Ring, void *Samples, ULONG Size)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Ring->Lock, &Irql);
    Ring->Samples = Samples;
    Ring->Size = Size;
    Ring->Offset = (ULONG)(Ring->Moved % Size);
    KeReleaseSpinLock(&Ring->Lock, Irql);
}

void RingDetach(RING *Ring, const void *Samples)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Ring->Lock, &Irql);
    if (Ring->Samples == Samples) {
        Ring->Samples = NULL;
    }
    KeReleaseSpinLock(&Ring->Lock, Irql);
}

void RingRewind(RING *Ring)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Ring->Lock, &Irql);
    Ring->Offset = 0;
    Ring->Moved = 0;
    KeReleaseSpinLock(&Ring->Lock, Irql);
}

bool RingIsAttached(RING *Ring)
{
    KIRQL Irql;
    bool  Attached;

    KeAcquireSpinLock(&Ring->Lock, &Irql);
    Attached = Ring->Samples != NULL;
    KeReleaseSpinLock(&Ring->Lock, Irql);
    return Attached;
}

ULONG RingPosition(RING *Ring)
{
    KIRQL   Irql;
    ULONG64 Position;
    ULONG   Offset;

    KeAcquireSpinLock(&Ring->Lock, &Irql);
    // Paused: everything that was moved has been heard.
    Position = Ring->Samples != NULL ? PlayPosition(Ring->Moved, Ring->Format, Now() - Ring->MovedTime)
                                     : Ring->Moved;
    Offset = Ring->Size != 0 ? (ULONG)(Position % Ring->Size) : 0;
    KeReleaseSpinLock(&Ring->Lock, Irql);
    return Offset;
}

// The caller holds the lock.
static void Move(RING *Ring, uint32_t Offset, uint32_t Count)
{
    Ring->Offset = Offset;
    Ring->Moved += (ULONG64)Count * PlayFrameBytes(Ring->Format);
    Ring->MovedTime = Now();
}

bool RingFetch(RING *Ring, int16_t *Samples, uint32_t Count, PLAY_VOLUME *Volume)
{
    KIRQL Irql;
    bool  Attached;

    KeAcquireSpinLock(&Ring->Lock, &Irql);
    Attached = Ring->Samples != NULL;
    if (Attached) {
        Move(Ring, PlayCopy(Samples, Count, Ring->Samples, Ring->Size, Ring->Offset, Volume,
                            Ring->Format->Channels), Count);
    }
    KeReleaseSpinLock(&Ring->Lock, Irql);
    return Attached;
}

bool RingStore(RING *Ring, const int16_t *Mono, uint32_t Count)
{
    KIRQL Irql;
    bool  Attached;

    KeAcquireSpinLock(&Ring->Lock, &Irql);
    Attached = Ring->Samples != NULL;
    if (Attached) {
        Move(Ring, PlayStore(Ring->Samples, Ring->Size, Ring->Offset, Mono, Count, Ring->Format->Channels), Count);
    }
    KeReleaseSpinLock(&Ring->Lock, Irql);
    return Attached;
}
