/* log - see log.h */
#include <windows.h>
#include <strsafe.h>
#include "log.h"

static const char     *const kFileName = "munchnfc.log";
static constexpr LONGLONG kMaxLogBytes = 1024 * 1024;
static constexpr size_t kMaxLine = 512;
static constexpr size_t kMaxPacketBytes = 64;
static constexpr unsigned kDataPacketTypeMask = 0xE0;
static constexpr unsigned char kRfNotification = 0x61;
static constexpr unsigned char kRfDiscover = 0x03;
static constexpr unsigned char kRfActivated = 0x05;
static constexpr size_t kTagKindBytes = 7;      // header, then IDs, protocol and technology

static HANDLE gFile = INVALID_HANDLE_VALUE;
static volatile LONGLONG gBytes;

static HANDLE OpenIn(_In_z_ const char *Folder)
{
    char          Path[MAX_PATH];
    LARGE_INTEGER Size = {};
    HANDLE        File;

    if (FAILED(StringCchPrintfA(Path, ARRAYSIZE(Path), "%s\\%s", Folder, kFileName))) {
        return INVALID_HANDLE_VALUE;
    }
    File = CreateFileA(Path, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if ((File != INVALID_HANDLE_VALUE) && GetFileSizeEx(File, &Size)) {
        gBytes = Size.QuadPart;
    }
    return File;
}

void LogOpen()
{
    char Folder[MAX_PATH];
    UINT Length = GetSystemWindowsDirectoryA(Folder, ARRAYSIZE(Folder));

    if ((Length > 0) && (Length < ARRAYSIZE(Folder)) && SUCCEEDED(StringCchCatA(Folder, ARRAYSIZE(Folder), "\\Temp"))) {
        gFile = OpenIn(Folder);
    }
    if (gFile == INVALID_HANDLE_VALUE) {
        Length = GetTempPathA(ARRAYSIZE(Folder), Folder);
        if ((Length > 0) && (Length < ARRAYSIZE(Folder))) {
            gFile = OpenIn(Folder);
        }
    }
}

void LogClose()
{
    if (gFile != INVALID_HANDLE_VALUE) {
        CloseHandle(gFile);
        gFile = INVALID_HANDLE_VALUE;
    }
}

void LogF(_In_z_ _Printf_format_string_ const char *Format, ...)
{
    char    Line[kMaxLine];
    size_t  Length = 0;
    DWORD   Written = 0;
    va_list Args;

    if ((gFile == INVALID_HANDLE_VALUE) || (gBytes >= kMaxLogBytes)) {
        return;
    }
    // A line that does not fit is cut, which is fine for a log.
    (void)StringCchPrintfA(Line, ARRAYSIZE(Line), "[%llu] ", GetTickCount64());
    (void)StringCchLengthA(Line, ARRAYSIZE(Line), &Length);
    va_start(Args, Format);
    (void)StringCchVPrintfA(Line + Length, ARRAYSIZE(Line) - 2 - Length, Format, Args);
    va_end(Args);
    (void)StringCchCatA(Line, ARRAYSIZE(Line), "\r\n");
    (void)StringCchLengthA(Line, ARRAYSIZE(Line), &Length);
    if (WriteFile(gFile, Line, static_cast<DWORD>(Length), &Written, nullptr)) {
        InterlockedAdd64(&gBytes, Written);
    }
}

void LogPacket(_In_z_ const char *Direction, _In_reads_bytes_(Length) const unsigned char *Packet, size_t Length)
{
    char   Hex[kMaxPacketBytes * 3 + 1] = "";
    size_t Limit = kMaxPacketBytes;
    size_t Index;

    if ((Length > 0) && ((Packet[0] & kDataPacketTypeMask) == 0)) {
        LogF("%s data, %Iu bytes", Direction, Length);
        return;
    }
    if ((Length > 1) && (Packet[0] == kRfNotification) && ((Packet[1] == kRfDiscover) || (Packet[1] == kRfActivated))) {
        Limit = kTagKindBytes;
    }
    for (Index = 0; (Index < Length) && (Index < Limit); Index++) {
        (void)StringCchPrintfA(&Hex[Index * 3], ARRAYSIZE(Hex) - Index * 3, "%02X ", Packet[Index]);
    }
    LogF("%s %s%s", Direction, Hex, (Length > Limit) ? "..." : "");
}
