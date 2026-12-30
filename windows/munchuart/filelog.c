/* filelog - see filelog.h */
#include <ntddk.h>
#include <stdarg.h>
#include <ntstrsafe.h>
#include "filelog.h"

#ifndef MUNCH_LOG_NAME
#error Define MUNCH_LOG_NAME, for example L"munchuart.log"
#endif

#define LOG_LINE_MAX  320

// Set to FILE_WRITE_THROUGH to keep the last lines when the phone resets.
#ifndef MUNCH_LOG_OPTIONS
#define MUNCH_LOG_OPTIONS  0
#endif

// Set to a size in bytes to stop there.
#ifndef MUNCH_LOG_LIMIT
#define MUNCH_LOG_LIMIT  0
#endif

static BOOLEAN IsFull(HANDLE File)
{
#if MUNCH_LOG_LIMIT
    FILE_STANDARD_INFORMATION Info;
    IO_STATUS_BLOCK           Io;

    return NT_SUCCESS(ZwQueryInformationFile(File, &Io, &Info, sizeof(Info), FileStandardInformation)) &&
           Info.EndOfFile.QuadPart >= MUNCH_LOG_LIMIT;
#else
    UNREFERENCED_PARAMETER(File);
    return FALSE;
#endif
}

void LogF(const char *Format, ...)
{
    char              Line[LOG_LINE_MAX];
    size_t            Length = 0;
    va_list           Args;
    UNICODE_STRING    Name = RTL_CONSTANT_STRING(L"\\SystemRoot\\Temp\\" MUNCH_LOG_NAME);
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK   Io;
    HANDLE            File;
    LARGE_INTEGER     Offset;
    LARGE_INTEGER     Ticks;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    KeQueryTickCount(&Ticks);
    (void)RtlStringCbPrintfA(Line, sizeof(Line), "[%lu] ", (ULONG)(Ticks.QuadPart * KeQueryTimeIncrement() / 10000));
    (void)RtlStringCbLengthA(Line, sizeof(Line), &Length);
    va_start(Args, Format);
    (void)RtlStringCbVPrintfA(Line + Length, sizeof(Line) - Length, Format, Args);
    va_end(Args);
    (void)RtlStringCbCatA(Line, sizeof(Line), "\r\n");
    (void)RtlStringCbLengthA(Line, sizeof(Line), &Length);

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&File, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &Attributes, &Io, NULL,
                                 FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | MUNCH_LOG_OPTIONS, NULL, 0))) {
        return;
    }
    Offset.HighPart = -1;
    Offset.LowPart = FILE_WRITE_TO_END_OF_FILE;
    if (!IsFull(File)) {
        (void)ZwWriteFile(File, NULL, NULL, NULL, &Io, Line, (ULONG)Length, &Offset, NULL);
    }
    (void)ZwClose(File);
}
