/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* soundmemory - buffers that the audio processor may reach while a stream is open. */
#pragma once

#include "platform.h"

typedef struct {
    PUCHAR  Buffer;
    ULONG   Size;
    ULONG64 Address;                            // as the audio processor sees it
    bool    Allowed;
} SOUND_MEMORY;

// Keeps a buffer that is already there.
bool SoundMemoryAllocate(SOUND_MEMORY *Memory, ULONG Size);
// Only when the audio processor cannot use the buffer any more.
void SoundMemoryFree(SOUND_MEMORY *Memory);
// Clears the buffer and lets the audio processor in.  Call SoundMemoryBlock afterwards, also after a failure.
bool SoundMemoryAllow(SOUND_MEMORY *Memory);
void SoundMemoryBlock(SOUND_MEMORY *Memory);
void SoundMemoryLogFaults(void);                // only while access is allowed
