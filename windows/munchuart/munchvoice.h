/*
 * munchvoice - how munchuart (Bluetooth serial port) and munchaudio (sound device) exchange the sound of a Bluetooth
 * headset, without needing each other: a named callback object of the kernel.
 *
 * During a voice link munchuart notifies the object for every voice packet from the headset, about every 7.5 ms, at
 * DISPATCH_LEVEL, with a MUNCH_VOICE as the first argument.  Whoever has registered reads FromHeadset and fills
 * ToHeadset, which is silence otherwise.  8 kHz, 16 bit, mono.
 */
#pragma once

#include <ntddk.h>

typedef struct {
    ULONG        Size;                      // of this structure
    ULONG        Count;                     // samples in each direction
    const SHORT *FromHeadset;
    SHORT       *ToHeadset;
} MUNCH_VOICE;

// Opens the object, and creates it if the other driver has not done so yet.  Free it with ObDereferenceObject.
static __inline NTSTATUS MunchVoiceOpen(PCALLBACK_OBJECT *Object)
{
    UNICODE_STRING    Name = RTL_CONSTANT_STRING(L"\\Callback\\MunchVoice");
    OBJECT_ATTRIBUTES Attributes;

    // Permanent: otherwise the name is gone as soon as this returns, and the other driver gets an object of its own.
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT | OBJ_KERNEL_HANDLE, NULL,
                               NULL);
    return ExCreateCallback(Object, &Attributes, TRUE, TRUE);
}
