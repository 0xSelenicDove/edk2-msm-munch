/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* mictest - see mictest.h */
#include "mictest.h"
#include "capture.h"
#include "microphone.h"
#include "wavecore.h"
#include "../munchuart/filelog.h"

#define SECONDS       5U
#define FRAMES        (SECONDS * WAVE_RATE)
#define SOUND_BYTES   (FRAMES * (ULONG)sizeof(int16_t))
#define PART_FRAMES   (WAVE_RATE / 2U)

static int16_t *mSound;
static ULONG    mCount;                         // frames

static bool Take(const int16_t *Samples, uint32_t Count)
{
    uint32_t Part = min(Count, FRAMES - mCount);

    RtlCopyMemory(mSound + mCount, Samples, Part * sizeof(int16_t));
    mCount += Part;
    return mCount < FRAMES;
}

static NTSTATUS Save(void)
{
    UNICODE_STRING    Name = RTL_CONSTANT_STRING(MIC_TEST_FILE);
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK   Io;
    HANDLE            File;
    NTSTATUS          Status;
    uint8_t           Header[WAVE_HEADER_BYTES];

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&File, GENERIC_WRITE | SYNCHRONIZE, &Attributes, &Io, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                          FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }
    WaveHeader(Header, mCount);
    Status = ZwWriteFile(File, NULL, NULL, NULL, &Io, Header, sizeof(Header), NULL, NULL);
    if (NT_SUCCESS(Status)) {
        Status = ZwWriteFile(File, NULL, NULL, NULL, &Io, mSound, mCount * (ULONG)sizeof(int16_t), NULL, NULL);
    }
    (void)ZwClose(File);
    return Status;
}

static void LogLevels(void)
{
    LONG  Loudest = 0;
    ULONG Start;

    for (Start = 0; Start < mCount; Start += PART_FRAMES) {
        WAVE_LEVEL Level = WaveLevel(mSound + Start, min(PART_FRAMES, mCount - Start));

        LogF("mic: at %lu ms: loudness %d, peak %d, center %d", Start / (WAVE_RATE / 1000U), Level.Loudness, Level.Peak,
             Level.Center);
        Loudest = max(Loudest, Level.Peak);
    }
    LogF("result: mic recording has %s, loudest %ld of 32767", Loudest != 0 ? "SOUND OR NOISE" : "NO SIGNAL", Loudest);
}

static void RecordAndSave(void)
{
    NTSTATUS Status;

    mCount = 0;
    if (MicrophoneOpen() && CaptureStart()) {
        LogF("mic: RECORDING for %u seconds", SECONDS);
        (void)CaptureRun(Take);
    }
    CaptureStop();
    MicrophoneClose();
    if (mCount == 0) {
        LogF("result: mic recorded NOTHING");
        return;
    }
    LogLevels();
    Status = Save();
    LogF("result: mic recording %s, status 0x%08x", NT_SUCCESS(Status) ? "SAVED" : "NOT SAVED", Status);
}

void MicTest(void)
{
    LogF("mic test: start");
    mSound = ExAllocatePool2(POOL_FLAG_NON_PAGED, SOUND_BYTES, MUNCH_AUDIO_TAG);
    if (mSound != NULL) {
        RecordAndSave();
        ExFreePoolWithTag(mSound, MUNCH_AUDIO_TAG);
        mSound = NULL;
    } else {
        LogF("result: mic no memory");
    }
    LogF("result: mic test FINISHED");
}
