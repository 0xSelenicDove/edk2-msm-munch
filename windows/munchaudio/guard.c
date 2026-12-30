/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* guard - see guard.h */
#include "guard.h"
#include "../munchuart/filelog.h"

#define VALUE_NAME  L"StartPending"

typedef struct {
    KEY_VALUE_PARTIAL_INFORMATION Header;
    UCHAR                         Rest[sizeof(ULONG)];
} VALUE_BUFFER;

static UNICODE_STRING mPath;

NTSTATUS GuardInit(PCUNICODE_STRING RegistryPath)
{
    mPath.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, RegistryPath->Length, MUNCH_AUDIO_TAG);
    if (mPath.Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mPath.MaximumLength = RegistryPath->Length;
    RtlCopyUnicodeString(&mPath, RegistryPath);
    return STATUS_SUCCESS;
}

void GuardFree(void)
{
    if (mPath.Buffer != NULL) {
        ExFreePoolWithTag(mPath.Buffer, MUNCH_AUDIO_TAG);
        mPath.Buffer = NULL;
    }
}

static HANDLE OpenKey(void)
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE            Key;
    NTSTATUS          Status;

    InitializeObjectAttributes(&Attributes, &mPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenKey(&Key, KEY_QUERY_VALUE | KEY_SET_VALUE, &Attributes);
    if (!NT_SUCCESS(Status)) {
        LogF("guard: cannot open the registry key, status 0x%08x", Status);
        return NULL;
    }
    return Key;
}

bool GuardIsArmed(void)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(VALUE_NAME);
    VALUE_BUFFER   Value;
    ULONG          Length;
    ULONG          Data = 0;
    HANDLE         Key = OpenKey();

    if (Key == NULL) {
        return false;
    }
    if (NT_SUCCESS(ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, &Value, sizeof(Value), &Length)) &&
        Value.Header.Type == REG_DWORD && Value.Header.DataLength == sizeof(Data)) {
        RtlCopyMemory(&Data, Value.Header.Data, sizeof(Data));
    }
    (void)ZwClose(Key);
    return Data != 0;
}

static void Set(ULONG Data, bool Flush)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(VALUE_NAME);
    HANDLE         Key = OpenKey();
    NTSTATUS       Status;

    if (Key == NULL) {
        return;
    }
    Status = ZwSetValueKey(Key, &Name, 0, REG_DWORD, &Data, sizeof(Data));
    if (NT_SUCCESS(Status) && Flush) {
        Status = ZwFlushKey(Key);
    }
    if (!NT_SUCCESS(Status)) {
        LogF("guard: cannot store %lu, status 0x%08x", Data, Status);
    }
    (void)ZwClose(Key);
}

void GuardArm(void)
{
    Set(1, true);
}

// Not flushed: that could take longer than the sound that is waiting in the buffer.  Windows writes it soon.
void GuardDisarm(void)
{
    Set(0, false);
}
